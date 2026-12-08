"""PC-side Vision LLM + 1-bit bitmap renderer for the AI Smart Pen.

Run (mock mode, no GPU/API key needed):
    MOCK_MODE=1 uvicorn server:app --host 0.0.0.0 --port 8000

Run (local Ollama Qwen2.5-VL):
    VLM_BASE_URL=http://127.0.0.1:11434/v1 VLM_MODEL=qwen2.5vl:7b uvicorn server:app --host 0.0.0.0 --port 8000
"""

from __future__ import annotations

import base64
import os
import struct
import time
from pathlib import Path

import httpx
from fastapi import FastAPI, HTTPException, Query, Request
from fastapi.responses import Response
from PIL import Image, ImageDraw, ImageFont

# Target inner display resolution (0.96" IPS 160x80)
SCREEN_W = 160
MAGIC = b"PENB"  # 4B magic + uint16 width + uint16 height + row-major 1-bit packed pixels

VLM_BASE_URL = os.getenv("VLM_BASE_URL", "http://127.0.0.1:11434/v1").rstrip("/")
VLM_API_KEY = os.getenv("VLM_API_KEY", "ollama")
VLM_MODEL = os.getenv("VLM_MODEL", "qwen2.5vl:7b")
MOCK_MODE = os.getenv("MOCK_MODE", "0") == "1"
SAVE_DEBUG_DIR = os.getenv("SAVE_DEBUG_DIR", "")

SYSTEM_PROMPT = (
    "你是微型笔载屏助手。屏幕很小（160×80），请严格遵守：\n"
    "1. 第一行直接给核心结论/答案（<=50字）；\n"
    "2. 空一行后再给精简步骤或要点（总字数<=180字）；\n"
    "3. 使用纯文本，不要 Markdown 粗体/标题符号。"
)

FONT_CANDIDATES = [
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
    r"C:\Windows\Fonts\simsun.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
]

app = FastAPI(title="AI Smart Pen PC Server")

# shortcut: in-memory single-user cache; replace with per-device dict if supporting multiple pens
_cache: dict[str, object] = {
    "text": "待机就绪：按下按键 1 拍摄 A4 纸内容。",
    "updated_at": 0.0,
    "last_latency_ms": 0,
}


def load_cjk_font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    custom = os.getenv("PEN_FONT_PATH", "")
    paths = ([custom] if custom else []) + FONT_CANDIDATES
    for p in paths:
        if p and Path(p).is_file():
            try:
                return ImageFont.truetype(p, size=size)
            except OSError:
                continue
    return ImageFont.load_default()


def wrap_text(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont, max_w: int) -> list[str]:
    lines: list[str] = []
    for para in text.replace("\r\n", "\n").split("\n"):
        if not para:
            lines.append("")
            continue
        cur = ""
        for ch in para:
            cand = cur + ch
            if draw.textlength(cand, font=font) > max_w and cur:
                lines.append(cur)
                cur = ch
            else:
                cur = cand
        if cur:
            lines.append(cur)
    return lines or ["(空内容)"]


def render_1bit_bitmap(text: str, font_size: int = 14, width: int = SCREEN_W) -> bytes:
    """Render UTF-8 text into a packed 1-bit monochrome bitmap with PENB header."""
    font_size = max(10, min(20, int(font_size)))
    font = load_cjk_font(font_size)
    pad_x, pad_y = 4, 4
    line_gap = 3
    line_h = font_size + line_gap

    probe = Image.new("1", (width, 16), 0)
    lines = wrap_text(ImageDraw.Draw(probe), text, font, width - pad_x * 2)

    height = max(80, pad_y * 2 + len(lines) * line_h)
    # Cap max vertical strip height to ~1280px (~25 KB) to fit comfortably in PSRAM & fast transfer
    height = min(height, 1280)

    img = Image.new("L", (width, height), 0)
    draw = ImageDraw.Draw(img)
    y = pad_y
    for ln in lines:
        if y + font_size > height:
            break
        draw.text((pad_x, y), ln, fill=255, font=font)
        y += line_h

    # Pack 1-bit MSB-first per row (row_bytes = ceil(width / 8))
    mono = img.point(lambda v: 1 if v >= 120 else 0, mode="1")
    raw_pixels = mono.tobytes()
    header = struct.pack("<4sHH", MAGIC, width, height)
    return header + raw_pixels


def call_vision_llm(jpeg_bytes: bytes, prompt: str) -> str:
    if MOCK_MODE:
        return (
            "【模拟结果】已收到清晰图像（"
            f"{len(jpeg_bytes) // 1024}KB）。\n\n"
            "1. 答案：(x - 1)e^x + C\n"
            "2. 令 u=x, dv=e^x dx，按分部积分公式展开即可。\n"
            "提示：设置 MOCK_MODE=0 并配置 Ollama/API 即可切换真模型。"
        )

    b64 = base64.b64encode(jpeg_bytes).decode("ascii")
    payload = {
        "model": VLM_MODEL,
        "temperature": 0.2,
        "max_tokens": 300,
        "messages": [
            {"role": "system", "content": SYSTEM_PROMPT},
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": prompt},
                    {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{b64}"}},
                ],
            },
        ],
    }
    headers = {"Authorization": f"Bearer {VLM_API_KEY}"}
    with httpx.Client(timeout=45.0) as client:
        resp = client.post(f"{VLM_BASE_URL}/chat/completions", json=payload, headers=headers)
        resp.raise_for_status()
        data = resp.json()
    return data["choices"][0]["message"]["content"].strip()


@app.get("/health")
def health() -> dict[str, object]:
    return {
        "ok": True,
        "mock_mode": MOCK_MODE,
        "model": VLM_MODEL,
        "cached_chars": len(str(_cache["text"])),
        "last_latency_ms": _cache["last_latency_ms"],
    }


@app.post("/capture")
async def capture(
    request: Request,
    font_size: int = Query(14, ge=10, le=20),
    prompt: str = Query("请识别画面中的主要文字或题目，并给出简洁解答。"),
) -> Response:
    jpeg_bytes = await request.body()
    if len(jpeg_bytes) < 512 or not jpeg_bytes.startswith(b"\xff\xd8"):
        raise HTTPException(status_code=400, detail="Expected valid JPEG payload")

    if SAVE_DEBUG_DIR:
        out_dir = Path(SAVE_DEBUG_DIR)
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / f"cap_{int(time.time())}.jpg").write_bytes(jpeg_bytes)

    t0 = time.perf_counter()
    try:
        answer = call_vision_llm(jpeg_bytes, prompt)
    except Exception as exc:  # noqa: BLE001
        answer = f"模型调用失败：{type(exc).__name__}\n请检查电脑端服务与模型配置。"
    elapsed_ms = int((time.perf_counter() - t0) * 1000)

    _cache["text"] = answer
    _cache["updated_at"] = time.time()
    _cache["last_latency_ms"] = elapsed_ms

    blob = render_1bit_bitmap(answer, font_size=font_size)
    return Response(
        content=blob,
        media_type="application/octet-stream",
        headers={"X-Latency-Ms": str(elapsed_ms), "X-Text-Len": str(len(answer))},
    )


@app.get("/render")
def render_cached(font_size: int = Query(14, ge=10, le=20)) -> Response:
    """Re-render cached last LLM text at a new font size (<50ms, no LLM rerun)."""
    blob = render_1bit_bitmap(str(_cache["text"]), font_size=font_size)
    return Response(content=blob, media_type="application/octet-stream")


if __name__ == "__main__":
    import uvicorn

    uvicorn.run(app, host="0.0.0.0", port=int(os.getenv("PORT", "8000")))
