"""AI Smart Pen V4 Vision & PENB Bitmap Core (USB-C Wired Bridge + Optional HTTP Server).

Features:
- 5MP image preprocessing: auto-rotate -> contrast/sharpen -> cap long edge <=2048px (JPEG q=85)
- Direct domestic OpenAI-compatible Vision API (Qwen-VL-Plus / Qwen-VL-Max / Doubao 1.5 Vision Pro)
- Multi-question full-page compact index prompt ([1] [2] [3], up to 4000px PENB 1-bit bitmap)
- Local bundled pixel-font discovery (pc_server/fonts/) exposed in /health to prevent Termux tofu boxes
- Used directly in-process by usb_bridge.py (V4 wired USB-C OTG) or standalone via uvicorn HTTP
"""

from __future__ import annotations

import asyncio
import base64
import hmac
import io
import json
import os
import struct
import time
from pathlib import Path
from typing import Iterable

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter, ImageFont

Image.MAX_IMAGE_PIXELS = 40_000_000

try:
    import httpx
except ImportError:  # Allow offline MOCK_MODE & unit checks without httpx installed
    httpx = None  # type: ignore[assignment]

try:
    from fastapi import FastAPI, HTTPException, Query, Request
    from fastapi.responses import Response
except ImportError:  # Optional: V4 USB wired mode (usb_bridge.py) works without FastAPI/Rust build on Termux
    FastAPI = None  # type: ignore[assignment]

def _env_int(name: str, default: int) -> int:
    raw = os.getenv(name)
    if raw is None or not raw.strip():
        return default
    try:
        return int(raw.strip())
    except ValueError:
        return default


SCREEN_W = 160
OLED_W = 128
MAX_BITMAP_H = 4000
MAX_OLED_H = 3000
MAX_UPLOAD_EDGE = _env_int("MAX_UPLOAD_EDGE", 2048)
MAX_BODY_BYTES = _env_int("MAX_BODY_BYTES", 8 * 1024 * 1024)
MAGIC = b"PENB"       # V4 160x80 IPS: 4B magic + uint16 width + uint16 height + 1-bit pixels
OLED_MAGIC = b"OLEB"  # V5 128x32 OLED: 4B magic + uint16 width + uint16 height + 1-bit pixels

VLM_BASE_URL = os.getenv("VLM_BASE_URL", "https://dashscope.aliyuncs.com/compatible-mode/v1").rstrip("/")
VLM_API_KEY = os.getenv("VLM_API_KEY", "")
VLM_MODEL = os.getenv("VLM_MODEL", "qwen-vl-plus")
PEN_SERVER_TOKEN = os.getenv("PEN_SERVER_TOKEN", "").strip()
MOCK_MODE = os.getenv("MOCK_MODE", "0") == "1"
DEFAULT_ROTATE_DEG = _env_int("CAPTURE_ROTATE_DEG", 0)
SAVE_DEBUG_DIR = os.getenv("SAVE_DEBUG_DIR", "")
VLM_TOTAL_BUDGET_S = 32.0
VLM_CALL_TIMEOUT_S = 22.0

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


def is_cjk_font_ready() -> bool:
    path = resolve_font_path()
    if not path:
        return False
    try:
        ImageFont.truetype(path, size=12)
        return True
    except OSError:
        return False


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
    try:
        img = Image.open(io.BytesIO(jpeg_bytes)).convert("RGB")
    except (OSError, Image.DecompressionBombError) as exc:
        raise ValueError(f"Invalid JPEG image: {type(exc).__name__}") from exc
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


class _TransientHttpError(RuntimeError):
    def __init__(self, code: int) -> None:
        super().__init__(f"HTTP {code}")
        self.code = code


def parse_sse_lines(lines: Iterable[str]) -> str:
    parts: list[str] = []
    for raw_line in lines:
        line = raw_line.strip()
        if not line.startswith("data:"):
            continue
        payload = line[5:].strip()
        if not payload:
            continue
        if payload == "[DONE]":
            break
        try:
            obj = json.loads(payload)
        except json.JSONDecodeError:
            continue
        choices = obj.get("choices") or []
        if not choices:
            continue
        choice = choices[0] or {}
        delta = choice.get("delta") or {}
        piece = delta.get("content")
        if not piece:
            msg = choice.get("message") or {}
            piece = msg.get("content")
        if isinstance(piece, str) and piece and piece != "null":
            parts.append(piece)
    return "".join(parts).strip()


async def _call_vlm_once(client: "httpx.AsyncClient", payload: dict[str, object], headers: dict[str, str]) -> str:
    async with client.stream("POST", f"{VLM_BASE_URL}/chat/completions", json=payload, headers=headers) as resp:
        if resp.status_code >= 400:
            raw_err = (await resp.aread()).decode("utf-8", errors="replace").strip()[:80]
            if resp.status_code == 429 or resp.status_code >= 500:
                raise _TransientHttpError(resp.status_code)
            raise RuntimeError(f"HTTP {resp.status_code}: {raw_err}" if raw_err else f"HTTP {resp.status_code}")

        ctype = resp.headers.get("content-type", "").lower()
        if "text/event-stream" in ctype:
            lines = [ln async for ln in resp.aiter_lines()]
            text = parse_sse_lines(lines)
        else:
            raw_body = (await resp.aread()).decode("utf-8", errors="replace")
            if raw_body.lstrip().startswith("data:"):
                text = parse_sse_lines(raw_body.splitlines())
            else:
                data = json.loads(raw_body)
                text = str(data["choices"][0]["message"]["content"]).strip()
    if not text:
        raise RuntimeError("Empty VLM Answer")
    return text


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
        "stream": True,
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
    headers = {"Authorization": f"Bearer {VLM_API_KEY}", "Accept": "text/event-stream"}
    deadline = time.monotonic() + VLM_TOTAL_BUDGET_S
    last_exc: Exception | None = None
    for attempt in range(2):
        remaining = deadline - time.monotonic()
        if remaining < 4.0:
            break
        timeout_s = min(VLM_CALL_TIMEOUT_S, remaining)
        try:
            async with httpx.AsyncClient(timeout=timeout_s) as client:
                return await _call_vlm_once(client, payload, headers)
        except Exception as exc:  # noqa: BLE001
            last_exc = exc
            retryable = isinstance(exc, (httpx.HTTPError, _TransientHttpError))
            left_after = deadline - time.monotonic()
            if not retryable or attempt == 1 or left_after < 8.0:
                raise
            await asyncio.sleep(0.5)
    raise last_exc or RuntimeError("VLM Call Err")


DEFAULT_CAPTURE_PROMPT = "请按从上到下顺序识别画面中的全部完整题目，并按格式给出答案与简短思路。"


async def process_capture_jpeg(
    jpeg_bytes: bytes,
    font_size: int = 16,
    rotate: int = DEFAULT_ROTATE_DEG,
    prompt: str = DEFAULT_CAPTURE_PROMPT,
    width: int = SCREEN_W,
    magic: bytes = MAGIC,
    min_h: int = 80,
    raise_on_vlm_error: bool = True,
) -> tuple[bytes, int, int]:
    """Validate, preprocess, call domestic VLM, cache answer, and render 1-bit PENB/OLEB bitmap."""
    if len(jpeg_bytes) < 512 or not jpeg_bytes.startswith(b"\xff\xd8"):
        raise ValueError("Expected valid JPEG payload")

    processed = await asyncio.to_thread(preprocess_jpeg, jpeg_bytes, rotate)

    if SAVE_DEBUG_DIR:
        out_dir = Path(SAVE_DEBUG_DIR)
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / f"cap_{time.time_ns()}.jpg").write_bytes(processed)

    t0 = time.perf_counter()
    try:
        answer = await call_vision_llm(processed, prompt)
    except Exception as exc:  # noqa: BLE001
        if raise_on_vlm_error:
            raise
        answer = f"模型调用失败：{type(exc).__name__}\n请检查手机 5G/Wi-Fi 与国内 API Key 配置。"
    elapsed_ms = int((time.perf_counter() - t0) * 1000)

    _cache["text"] = answer
    _cache["updated_at"] = time.time()
    _cache["last_latency_ms"] = elapsed_ms

    blob = await asyncio.to_thread(
        render_1bit_bitmap, answer, font_size=font_size, width=width, magic=magic, min_h=min_h
    )
    return blob, elapsed_ms, len(answer)


def render_cached_bitmap(
    font_size: int = 16,
    width: int = SCREEN_W,
    magic: bytes = MAGIC,
    min_h: int = 80,
) -> bytes:
    return render_1bit_bitmap(str(_cache["text"]), font_size=font_size, width=width, magic=magic, min_h=min_h)


if app is not None:
    def _check_auth(request: Request) -> None:
        if not PEN_SERVER_TOKEN:
            return
        auth = request.headers.get("authorization", "")
        expected = f"Bearer {PEN_SERVER_TOKEN}"
        if not hmac.compare_digest(auth, expected):
            raise HTTPException(status_code=401, detail="Unauthorized")


    @app.get("/health")
    def health() -> dict[str, object]:
        font_path = resolve_font_path()
        font_name = Path(font_path).name if font_path else "PIL_DEFAULT_ASCII_ONLY"
        return {
            "ok": True,
            "version": "v5",
            "mock_mode": MOCK_MODE,
            "model": VLM_MODEL,
            "font_name": font_name,
            "font_path": font_name,
            "cjk_font_ready": is_cjk_font_ready(),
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
        _check_auth(request)
        raw_cl = request.headers.get("content-length")
        if raw_cl and raw_cl.isdigit() and int(raw_cl) > MAX_BODY_BYTES:
            raise HTTPException(status_code=413, detail=f"Payload exceeds {MAX_BODY_BYTES} bytes")

        chunks = bytearray()
        async for chunk in request.stream():
            chunks.extend(chunk)
            if len(chunks) > MAX_BODY_BYTES:
                raise HTTPException(status_code=413, detail=f"Payload exceeds {MAX_BODY_BYTES} bytes")
        jpeg_bytes = bytes(chunks)

        try:
            blob, elapsed_ms, text_len = await process_capture_jpeg(
                jpeg_bytes, font_size=font_size, rotate=rotate, prompt=prompt
            )
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        except Exception as exc:
            raise HTTPException(status_code=502, detail=f"VLM upstream error: {type(exc).__name__}") from exc
        return Response(
            content=blob,
            media_type="application/octet-stream",
            headers={"X-Latency-Ms": str(elapsed_ms), "X-Text-Len": str(text_len)},
        )


    @app.get("/render")
    def render_cached(request: Request, font_size: int = Query(16, ge=10, le=20)) -> Response:
        _check_auth(request)
        blob = render_cached_bitmap(font_size=font_size)
        return Response(content=blob, media_type="application/octet-stream")


if __name__ == "__main__":
    import uvicorn

    host = os.getenv("HOST", "127.0.0.1")
    uvicorn.run(app, host=host, port=_env_int("PORT", 8000))
