"""AI Smart Pen V4 Vision & PENB Bitmap Core (USB-C Wired Bridge + Optional HTTP Server).

Features:
- 5MP image preprocessing: auto-rotate -> contrast/sharpen -> cap long edge <=2048px (JPEG q=85)
- Direct domestic OpenAI-compatible Vision API (Qwen-VL-Plus / Qwen-VL-Max / Doubao 1.5 Vision Pro)
- Multi-question full-page compact index prompt ([1] [2] [3], up to 4000px PENB 1-bit bitmap)
- Local bundled pixel-font discovery (pc_server/fonts/) exposed in /health to prevent Termux tofu boxes
- Used directly in-process by usb_bridge.py (V4 wired USB-C OTG) or standalone via uvicorn HTTP
"""

from __future__ import annotations

import base64
import io
import os
import struct
import time
from pathlib import Path

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter, ImageFont

try:
    import httpx
except ImportError:  # Allow offline MOCK_MODE & unit checks without httpx installed
    httpx = None  # type: ignore[assignment]

try:
    from fastapi import FastAPI, HTTPException, Query, Request
    from fastapi.responses import Response
except ImportError:  # Optional: V4 USB wired mode (usb_bridge.py) works without FastAPI/Rust build on Termux
    FastAPI = None  # type: ignore[assignment]

SCREEN_W = 160
OLED_W = 128
MAX_BITMAP_H = 4000
MAX_OLED_H = 3000
MAX_UPLOAD_EDGE = int(os.getenv("MAX_UPLOAD_EDGE", "2048"))
MAGIC = b"PENB"       # V4 160x80 IPS: 4B magic + uint16 width + uint16 height + 1-bit pixels
OLED_MAGIC = b"OLEB"  # V5 128x32 OLED: 4B magic + uint16 width + uint16 height + 1-bit pixels

VLM_BASE_URL = os.getenv("VLM_BASE_URL", "https://dashscope.aliyuncs.com/compatible-mode/v1").rstrip("/")
VLM_API_KEY = os.getenv("VLM_API_KEY", "")
VLM_MODEL = os.getenv("VLM_MODEL", "qwen-vl-plus")
MOCK_MODE = os.getenv("MOCK_MODE", "0") == "1"
DEFAULT_ROTATE_DEG = int(os.getenv("CAPTURE_ROTATE_DEG", "0"))
SAVE_DEBUG_DIR = os.getenv("SAVE_DEBUG_DIR", "")

SYSTEM_PROMPT = (
    "你是微型条形屏学习助手。画面可能包含多道题，请按从上到下、从左到右顺序一次性给出全部完整题目的解答：\n"
    "1. 每题以 [1] [2] [3] 开头，第一行直接给最终答案 + 括号内一句核心思路（<=35字）；\n"
    "2. 禁用 Markdown 标题/粗体、复杂 LaTeX（如 \\frac）和宽表格，公式一律写成纯文本（如 x^2、sqrt(x)、∫[0,1]）；\n"
    "3. 若某题被切边不完整，标注“[缺题略过]”不要瞎猜。"
)

FONTS_DIR = Path(__file__).parent / "fonts"
FONT_CANDIDATES = [
    str(FONTS_DIR / "fusion-pixel-12px-zh_hans.otf"),
    str(FONTS_DIR / "ChillBitmap_16px.ttf"),
    str(FONTS_DIR / "BoutiqueBitmap9x9_1.9.ttf"),
    str(FONTS_DIR / "unifont.otf"),
    str(FONTS_DIR / "unifont.ttf"),
    r"C:\Windows\Fonts\simsun.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    "/data/data/com.termux/files/usr/share/fonts/TTF/unifont.ttf",
    "/system/fonts/NotoSansCJK-Regular.ttc",
    "/system/fonts/NotoSansSC-Regular.otf",
    "/system/fonts/DroidSansFallback.ttf",
    "/System/Library/Fonts/PingFang.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
]

app = FastAPI(title="AI Smart Pen V5 Server") if FastAPI is not None else None

# shortcut: in-memory single-user cache; persist to SQLite if adding a mobile history screen
_cache: dict[str, object] = {
    "text": "V5 USB 就绪：短按按键 1 触发 UVC 自动对焦拍全页，长按切换标准/HD 模式。",
    "updated_at": 0.0,
    "last_latency_ms": 0,
}


def resolve_font_path() -> str | None:
    custom = os.getenv("PEN_FONT_PATH", "")
    paths = ([custom] if custom else []) + FONT_CANDIDATES
    for p in paths:
        if p and Path(p).is_file():
            return p
    return None


def load_pixel_font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    path = resolve_font_path()
    if path:
        try:
            return ImageFont.truetype(path, size=size)
        except OSError:
            pass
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


def render_1bit_bitmap(
    text: str,
    font_size: int = 16,
    width: int = SCREEN_W,
    magic: bytes = MAGIC,
    min_h: int = 80,
) -> bytes:
    """Render UTF-8 text into crisp non-antialiased 1-bit monochrome PENB/OLEB bitmap."""
    font_size = max(10, min(20, int(font_size)))
    font = load_pixel_font(font_size)
    is_oled = width <= OLED_W
    pad_x, pad_y = (1, 0) if is_oled else (3, 3)
    line_h = font_size + 2
    usable_w = width - pad_x * 2 - (2 if is_oled else 3)

    probe = Image.new("1", (width, 16), 0)
    probe_draw = ImageDraw.Draw(probe)
    probe_draw.fontmode = "1"
    lines = wrap_text(probe_draw, text, font, usable_w)

    max_h = MAX_OLED_H if is_oled else MAX_BITMAP_H
    height = min(max_h, max(min_h, pad_y * 2 + len(lines) * line_h))
    mono = Image.new("1", (width, height), 0)
    draw = ImageDraw.Draw(mono)
    draw.fontmode = "1"

    y = pad_y
    for ln in lines:
        if y + font_size > height:
            break
        draw.text((pad_x, y), ln, fill=1, font=font)
        y += line_h

    header = struct.pack("<4sHH", magic, width, height)
    return header + mono.tobytes()


def preprocess_jpeg(jpeg_bytes: bytes, deg: int) -> bytes:
    """V3 5MP pipeline: auto-rotate -> light contrast/sharpen -> cap long edge <=2048px."""
    img = Image.open(io.BytesIO(jpeg_bytes)).convert("RGB")
    deg = deg % 360
    if deg in (90, 180, 270):
        img = img.rotate(-deg, expand=True)

    w, h = img.size
    longest = max(w, h)
    if longest > MAX_UPLOAD_EDGE:
        scale = MAX_UPLOAD_EDGE / float(longest)
        img = img.resize((int(w * scale), int(h * scale)), Image.Resampling.LANCZOS)

    img = ImageEnhance.Contrast(img).enhance(1.15)
    img = img.filter(ImageFilter.UnsharpMask(radius=1.2, percent=120, threshold=3))

    buf = io.BytesIO()
    img.save(buf, format="JPEG", quality=85, optimize=True)
    return buf.getvalue()


async def call_vision_llm(jpeg_bytes: bytes, prompt: str) -> str:
    if MOCK_MODE:
        return (
            f"[1] (x-1)e^x + C (分部积分 u=x, dv=e^x dx; 处理后 {len(jpeg_bytes) // 1024}KB)\n\n"
            "[2] S_10 = 100 (等差数列 a1=1, a10=19, S=10*20/2)\n\n"
            "[3] P = 1/6 (36种等可能组合中点数和为7共6种)\n\n"
            "提示: 当前为 MOCK_MODE，配置国内 Qwen-VL / 豆包 API Key 即切换真模型。"
        )
    if not VLM_API_KEY:
        raise ValueError("Missing VLM_API_KEY")
    if httpx is None:
        raise RuntimeError("Missing httpx: run `pip install httpx`")

    b64 = base64.b64encode(jpeg_bytes).decode("ascii")
    payload = {
        "model": VLM_MODEL,
        "temperature": 0.2,
        "max_tokens": 1000,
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
    async with httpx.AsyncClient(timeout=30.0) as client:
        resp = await client.post(f"{VLM_BASE_URL}/chat/completions", json=payload, headers=headers)
        resp.raise_for_status()
        data = resp.json()
    return data["choices"][0]["message"]["content"].strip()


DEFAULT_CAPTURE_PROMPT = "请按从上到下顺序识别画面中的全部完整题目，并按格式给出答案与简短思路。"


async def process_capture_jpeg(
    jpeg_bytes: bytes,
    font_size: int = 16,
    rotate: int = DEFAULT_ROTATE_DEG,
    prompt: str = DEFAULT_CAPTURE_PROMPT,
    width: int = SCREEN_W,
    magic: bytes = MAGIC,
    min_h: int = 80,
) -> tuple[bytes, int, int]:
    """Validate, preprocess, call domestic VLM, cache answer, and render 1-bit PENB/OLEB bitmap."""
    if len(jpeg_bytes) < 512 or not jpeg_bytes.startswith(b"\xff\xd8"):
        raise ValueError("Expected valid JPEG payload")

    processed = preprocess_jpeg(jpeg_bytes, rotate)

    if SAVE_DEBUG_DIR:
        out_dir = Path(SAVE_DEBUG_DIR)
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / f"cap_{int(time.time())}.jpg").write_bytes(processed)

    t0 = time.perf_counter()
    try:
        answer = await call_vision_llm(processed, prompt)
    except Exception as exc:  # noqa: BLE001
        answer = f"模型调用失败：{type(exc).__name__}\n请检查手机 5G/Wi-Fi 与国内 API Key 配置。"
    elapsed_ms = int((time.perf_counter() - t0) * 1000)

    _cache["text"] = answer
    _cache["updated_at"] = time.time()
    _cache["last_latency_ms"] = elapsed_ms

    blob = render_1bit_bitmap(answer, font_size=font_size, width=width, magic=magic, min_h=min_h)
    return blob, elapsed_ms, len(answer)


def render_cached_bitmap(
    font_size: int = 16,
    width: int = SCREEN_W,
    magic: bytes = MAGIC,
    min_h: int = 80,
) -> bytes:
    return render_1bit_bitmap(str(_cache["text"]), font_size=font_size, width=width, magic=magic, min_h=min_h)


if app is not None:
    @app.get("/health")
    def health() -> dict[str, object]:
        font_path = resolve_font_path()
        return {
            "ok": True,
            "version": "v5",
            "mock_mode": MOCK_MODE,
            "model": VLM_MODEL,
            "font_path": font_path or "PIL_DEFAULT_ASCII_ONLY",
            "cjk_font_ready": font_path is not None,
            "cached_chars": len(str(_cache["text"])),
            "last_latency_ms": _cache["last_latency_ms"],
        }


    @app.post("/capture")
    async def capture(
        request: Request,
        font_size: int = Query(16, ge=10, le=20),
        rotate: int = Query(DEFAULT_ROTATE_DEG),
        prompt: str = Query(DEFAULT_CAPTURE_PROMPT),
    ) -> Response:
        jpeg_bytes = await request.body()
        try:
            blob, elapsed_ms, text_len = await process_capture_jpeg(
                jpeg_bytes, font_size=font_size, rotate=rotate, prompt=prompt
            )
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        return Response(
            content=blob,
            media_type="application/octet-stream",
            headers={"X-Latency-Ms": str(elapsed_ms), "X-Text-Len": str(text_len)},
        )


    @app.get("/render")
    def render_cached(font_size: int = Query(16, ge=10, le=20)) -> Response:
        blob = render_cached_bitmap(font_size=font_size)
        return Response(content=blob, media_type="application/octet-stream")


if __name__ == "__main__":
    import uvicorn

    uvicorn.run(app, host="0.0.0.0", port=int(os.getenv("PORT", "8000")))
