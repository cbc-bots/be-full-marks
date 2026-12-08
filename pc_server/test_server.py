"""Self-check for pc_server/server.py (runs offline in MOCK_MODE)."""

from __future__ import annotations

import io
import os
import struct
import sys

os.environ["MOCK_MODE"] = "1"

from PIL import Image  # noqa: E402
from fastapi.testclient import TestClient  # noqa: E402

import server  # noqa: E402


def make_dummy_jpeg() -> bytes:
    img = Image.new("RGB", (640, 480), (250, 250, 245))
    buf = io.BytesIO()
    img.save(buf, format="JPEG", quality=85)
    return buf.getvalue()


def parse_penb(blob: bytes) -> tuple[int, int, bytes]:
    assert len(blob) > 8, "Payload too short"
    magic, w, h = struct.unpack("<4sHH", blob[:8])
    assert magic == b"PENB", f"Bad magic: {magic!r}"
    assert w == 160 and h >= 80, f"Unexpected dimensions: {w}x{h}"
    expected_len = 8 + ((w + 7) // 8) * h
    assert len(blob) == expected_len, f"Length mismatch: {len(blob)} != {expected_len}"
    pixels = blob[8:]
    assert any(b != 0 for b in pixels), "Rendered bitmap is completely blank"
    return w, h, pixels


def main() -> None:
    client = TestClient(server.app)

    # 1. Health check
    r = client.get("/health")
    assert r.status_code == 200 and r.json()["ok"] is True

    # 2. Reject invalid non-JPEG payload
    bad = client.post("/capture", content=b"not-a-jpeg")
    assert bad.status_code == 400

    # 3. Valid JPEG capture -> PENB 1-bit bitmap
    jpg = make_dummy_jpeg()
    cap = client.post("/capture?font_size=14", content=jpg, headers={"Content-Type": "image/jpeg"})
    assert cap.status_code == 200
    w14, h14, _ = parse_penb(cap.content)

    # 4. Cached font-size re-render (12px vs 16px)
    r12 = client.get("/render?font_size=12")
    r16 = client.get("/render?font_size=16")
    assert r12.status_code == 200 and r16.status_code == 200
    _, h12, _ = parse_penb(r12.content)
    _, h16, _ = parse_penb(r16.content)
    assert h16 >= h12, f"Expected larger font height ({h16}) >= smaller ({h12})"

    print(f"PASS: /health, /capture ({w14}x{h14}, {len(cap.content)}B), /render (12px={h12}px, 16px={h16}px)")


if __name__ == "__main__":
    main()
    sys.exit(0)
