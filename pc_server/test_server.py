"""Self-check for AI Smart Pen V5/V4 (SPV5 + SPV4 USB CDC protocol + server.py in MOCK_MODE)."""

from __future__ import annotations

import asyncio
import io
import os
import struct
import sys

os.environ["MOCK_MODE"] = "1"

from PIL import Image  # noqa: E402

import server  # noqa: E402
import usb_bridge  # noqa: E402


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def make_dummy_5mp_jpeg() -> bytes:
    img = Image.new("RGB", (2592, 1944), (250, 250, 245))
    buf = io.BytesIO()
    img.save(buf, format="JPEG", quality=85)
    return buf.getvalue()


def parse_bitmap(blob: bytes, expected_magic: bytes, expected_w: int, min_h: int) -> tuple[int, int, bytes]:
    check(len(blob) > 8, "Payload too short")
    magic, w, h = struct.unpack("<4sHH", blob[:8])
    check(magic == expected_magic, f"Bad magic: {magic!r}")
    check(w == expected_w and min_h <= h <= server.MAX_BITMAP_H, f"Unexpected dimensions: {w}x{h}")
    expected_len = 8 + ((w + 7) // 8) * h
    check(len(blob) == expected_len, f"Length mismatch: {len(blob)} != {expected_len}")
    pixels = blob[8:]
    check(any(b != 0 for b in pixels), "Rendered bitmap is completely blank")
    return w, h, pixels


def parse_penb(blob: bytes) -> tuple[int, int, bytes]:
    return parse_bitmap(blob, b"PENB", 160, 80)


def parse_oleb(blob: bytes) -> tuple[int, int, bytes]:
    return parse_bitmap(blob, b"OLEB", 128, 32)


class LoopbackTransport:
    def __init__(self, rx_bytes: bytes) -> None:
        self._rx = bytearray(rx_bytes)
        self.tx = bytearray()

    def read(self, n: int, timeout_ms: int = 1000) -> bytes:
        out = bytes(self._rx[:n])
        del self._rx[: len(out)]
        return out

    def write(self, data: bytes) -> None:
        self.tx.extend(data)

    def close(self) -> None:
        pass


def test_http_api(jpg: bytes | None = None) -> None:
    jpg = jpg or make_dummy_5mp_jpeg()
    if server.app is None:
        print("SKIP HTTP V4: fastapi not installed (optional for V4 USB wired mode)")
        return
    from fastapi.testclient import TestClient

    client = TestClient(server.app)

    r = client.get("/health")
    data = r.json()
    check(r.status_code == 200 and data["ok"] is True and data["version"] == "v5", "Bad /health")
    check("font_path" in data and data["cjk_font_ready"] is True, "Missing font info")

    bad = client.post("/capture", content=b"not-a-jpeg")
    check(bad.status_code == 400, f"Expected 400, got {bad.status_code}")

    cap = client.post("/capture?font_size=16&rotate=90", content=jpg, headers={"Content-Type": "image/jpeg"})
    check(cap.status_code == 200, f"Expected 200, got {cap.status_code}")
    w16, h16, _ = parse_penb(cap.content)

    r12 = client.get("/render?font_size=12")
    r16 = client.get("/render?font_size=16")
    check(r12.status_code == 200 and r16.status_code == 200, "Bad /render status")
    _, h12, _ = parse_penb(r12.content)
    _, h16_cached, _ = parse_penb(r16.content)
    check(h16_cached >= h12, "Expected 16px >= 12px height")
    print(f"PASS HTTP V4: /health (font={data['font_path']}), /capture 5MP ({w16}x{h16}), /render (12px={h12}, 16px={h16_cached})")


def test_usb_spv4_protocol(jpg: bytes | None = None) -> None:
    jpg = jpg or make_dummy_5mp_jpeg()
    # 1. Noise-resilient framing + PING -> PONG
    stream = b"ESP-ROM:esp32s3 boot noise\r\n" + usb_bridge.pack_frame(usb_bridge.CMD_PING)
    tr = LoopbackTransport(stream)
    frame = usb_bridge.read_frame(tr)
    check(frame == (usb_bridge.CMD_PING, b""), "SPV4 PING mismatch")
    rcmd, rpayload = asyncio.run(usb_bridge.handle_frame(*frame))
    check(rcmd == usb_bridge.CMD_PONG and rpayload.startswith(b"OK|"), "SPV4 PONG mismatch")

    # 2. CAPTURE 5MP JPEG -> PENB_OK + CRC32 round-trip
    cap_frame = usb_bridge.pack_frame(usb_bridge.CMD_CAPTURE, bytes([16, 1]) + jpg)
    tr_cap = LoopbackTransport(cap_frame)
    cmd, payload = usb_bridge.read_frame(tr_cap)
    check(cmd == usb_bridge.CMD_CAPTURE, "SPV4 CMD_CAPTURE mismatch")
    rcmd, penb = asyncio.run(usb_bridge.handle_frame(cmd, payload))
    check(rcmd == usb_bridge.CMD_PENB_OK, "SPV4 PENB_OK mismatch")
    w, h, _ = parse_penb(penb)

    # Verify packed response parses cleanly back on receiver side
    tr_resp = LoopbackTransport(usb_bridge.pack_frame(rcmd, penb))
    out_cmd, out_penb = usb_bridge.read_frame(tr_resp)
    check(out_cmd == usb_bridge.CMD_PENB_OK and out_penb == penb, "SPV4 round-trip mismatch")

    # 3. RENDER cached answer at 12px
    rcmd12, penb12 = asyncio.run(usb_bridge.handle_frame(usb_bridge.CMD_RENDER, bytes([12])))
    check(rcmd12 == usb_bridge.CMD_PENB_OK, "SPV4 RENDER mismatch")
    _, h12, _ = parse_penb(penb12)
    check(h >= h12, "SPV4 16px should be >= 12px")

    # 4. Corrupt CRC rejection
    bad_crc = bytearray(usb_bridge.pack_frame(usb_bridge.CMD_RENDER, bytes([16])))
    bad_crc[-1] ^= 0xFF
    try:
        usb_bridge.read_frame(LoopbackTransport(bytes(bad_crc)))
        raise AssertionError("Expected CRC ValueError")
    except ValueError as exc:
        check("CRC mismatch" in str(exc), f"Unexpected ValueError: {exc}")

    # 5. USB CDC descriptor parser sanity check (Comm if=0, Data if=1, Bulk IN=0x82, OUT=0x02)
    fake_desc = bytes([
        9, 0x04, 0, 0, 1, 0x02, 2, 0, 0,
        9, 0x04, 1, 0, 2, 0x0A, 0, 0, 0,
        7, 0x05, 0x02, 0x02, 64, 0, 0,
        7, 0x05, 0x82, 0x02, 64, 0, 0,
    ])
    check(usb_bridge.parse_cdc_endpoints(fake_desc) == (0, 1, 0x82, 0x02), "CDC parser mismatch")
    print(f"PASS USB SPV4: noise-sync PING/PONG, 5MP CAPTURE ({w}x{h}), RENDER (12px={h12}), CRC-reject, CDC-desc")


def test_usb_spv5_protocol(jpg: bytes | None = None) -> None:
    jpg = jpg or make_dummy_5mp_jpeg()
    m5 = usb_bridge.FRAME_MAGIC_V5
    # 1. Noise-resilient SPV5 PING -> PONG
    tr = LoopbackTransport(b"ESP32-C3 boot\r\n" + usb_bridge.pack_frame(usb_bridge.CMD_PING, magic=m5))
    frame = usb_bridge.read_frame(tr, magic=m5)
    check(frame == (usb_bridge.CMD_PING, b""), "SPV5 PING mismatch")
    rcmd, rpayload = asyncio.run(usb_bridge.handle_frame(*frame, mode="v5"))
    check(rcmd == usb_bridge.CMD_PONG and rpayload.startswith(b"OK|"), "SPV5 PONG mismatch")

    # 2. V5 UVC Trigger -> OLEB 128xH OLED bitmap round-trip
    trig = usb_bridge.pack_frame(usb_bridge.CMD_TRIGGER_CAPTURE, bytes([14, 1]), magic=m5)
    cmd, payload = usb_bridge.read_frame(LoopbackTransport(trig), magic=m5)
    check(cmd == usb_bridge.CMD_TRIGGER_CAPTURE, "SPV5 TRIGGER mismatch")
    rcmd, oleb = asyncio.run(usb_bridge.handle_frame(cmd, payload, mode="v5"))
    check(rcmd == usb_bridge.CMD_OLEB_OK, "SPV5 OLEB_OK mismatch")
    w, h, _ = parse_oleb(oleb)
    check(len(oleb) <= 49152, f"OLEB payload {len(oleb)} exceeds firmware MAX_BITMAP_BYTES")

    # 3. V5 12px cached re-render & V5 font clamping [10, 16]
    rcmd12, oleb12 = asyncio.run(usb_bridge.handle_frame(usb_bridge.CMD_RENDER, bytes([12]), mode="v5"))
    check(rcmd12 == usb_bridge.CMD_OLEB_OK, "SPV5 RENDER mismatch")
    _, h12, _ = parse_oleb(oleb12)
    check(h >= h12, "SPV5 14px should be >= 12px")

    _, oleb16 = asyncio.run(usb_bridge.handle_frame(usb_bridge.CMD_RENDER, bytes([16]), mode="v5"))
    _, oleb20 = asyncio.run(usb_bridge.handle_frame(usb_bridge.CMD_RENDER, bytes([20]), mode="v5"))
    check(oleb16 == oleb20, "SPV5 CMD_RENDER should clamp font_size to <= 16")

    long_oleb = server.render_1bit_bitmap("测试" * 2000, font_size=14, width=server.OLED_W, magic=server.OLED_MAGIC, min_h=32)
    _, long_h, _ = parse_oleb(long_oleb)
    check(long_h <= server.MAX_OLED_H and len(long_oleb) <= 49152, "Long OLEB exceeded cap")

    check(server.is_cjk_font_ready(), "Bundled CJK pixel font missing/unreadable from pc_server/fonts/")
    zh_oleb = server.render_1bit_bitmap("答案", font_size=14, width=server.OLED_W, magic=server.OLED_MAGIC, min_h=32)
    q_oleb = server.render_1bit_bitmap("??", font_size=14, width=server.OLED_W, magic=server.OLED_MAGIC, min_h=32)
    _, _, zh_pix = parse_oleb(zh_oleb)
    _, _, q_pix = parse_oleb(q_oleb)
    check(any(b != 0 for b in zh_pix) and zh_pix != q_pix, "Chinese glyphs rendered as tofu/fallback")

    # 4. SSE parser check
    sse_lines = [
        'data: {"choices":[{"delta":{"role":"assistant"}}]}',
        'data: {"choices":[{"delta":{"content":"[1] x = 2"}}]}',
        'data: {"choices":[{"delta":{"content":" (移项)"}}]}',
        "data: [DONE]",
        'data: {"choices":[{"delta":{"content":"IGNORED"}}]}',
    ]
    check(server.parse_sse_lines(sse_lines) == "[1] x = 2 (移项)", "SSE parser failed")

    # 5. Corrupt JPEG raises ValueError
    try:
        server.preprocess_jpeg(b"\xff\xd8" + b"\x00" * 600, 0)
        raise AssertionError("Expected ValueError for corrupt JPEG")
    except ValueError:
        pass

    # 6. VLM error returns CMD_ERR and does not overwrite cache
    prev_cache = server._cache["text"]
    prev_mock = server.MOCK_MODE
    prev_key = server.VLM_API_KEY
    try:
        server.MOCK_MODE = False
        server.VLM_API_KEY = ""
        err_cmd, err_payload = asyncio.run(
            usb_bridge.handle_frame(
                usb_bridge.CMD_TRIGGER_CAPTURE,
                bytes([14, 0]),
                mode="v5",
                uvc_grabber=lambda _hd: jpg,
            )
        )
        check(err_cmd == usb_bridge.CMD_ERR, f"Expected CMD_ERR, got 0x{err_cmd:02x}")
        check(b"VLM_API_KEY" in err_payload, f"Unexpected err payload: {err_payload!r}")
        check(server._cache["text"] == prev_cache, "Cache should not be overwritten on VLM error")
    finally:
        server.MOCK_MODE = prev_mock
        server.VLM_API_KEY = prev_key

    print(f"PASS USB SPV5: noise-sync PING/PONG, UVC TRIGGER ({w}x{h} OLEB), RENDER (12px={h12}), SSE/ERR/CJK=OK")


def main() -> None:
    jpg = make_dummy_5mp_jpeg()
    test_http_api(jpg)
    test_usb_spv4_protocol(jpg)
    test_usb_spv5_protocol(jpg)


if __name__ == "__main__":
    main()
    sys.exit(0)
