"""AI Smart Pen V5/V4 USB-C OTG Bridge (Android vivo S60 Termux + PC).

Speaks the SPV5 (V5: UVC + ESP32-C3/RP2040) / SPV4 binary CRC32 framed protocol over native USB CDC
and invokes server.py vision/rendering in-process (single command, zero Wi-Fi/hotspot):

  PC usage:
      python usb_bridge.py --mode v5 --uvc-index 0   # omit --port to auto-detect ESP32-C3/S3/RP2040

  Android vivo S60 (Termux + Termux:API, no root):
      DEV=$(termux-usb -l | tr -d '[]" \\n' | cut -d',' -f1)
      termux-usb -r -e "python usb_bridge.py --mode v5 --termux-fd" "$DEV"
"""

from __future__ import annotations

import argparse
import asyncio
import ctypes
import ctypes.util
import io
import struct
import sys
import time
import zlib
from typing import Callable, Protocol

from PIL import Image

import server

FRAME_MAGIC_V5 = b"SPV5"
FRAME_MAGIC_V4 = b"SPV4"
FRAME_MAGIC = FRAME_MAGIC_V4  # Backward-compatible alias

CMD_PING = 0x01
CMD_CAPTURE = 0x02          # V4: pen sends JPEG payload
CMD_RENDER = 0x03           # V4 & V5: re-render cached text
CMD_TRIGGER_CAPTURE = 0x04  # V5: pen sends 2B trigger, host grabs UVC camera frame
CMD_PONG = 0x81
CMD_PENB_OK = 0x82          # V4: 160x80 IPS PENB bitmap
CMD_OLEB_OK = 0x84          # V5: 128x32 OLED OLEB bitmap
CMD_ERR = 0x8F

MAX_FRAME_BYTES = 2 * 1024 * 1024  # 2MB cap protects against corrupted length headers
ROTATE_MAP = {0: 0, 1: 90, 2: 180, 3: 270}


class ByteTransport(Protocol):
    def read(self, n: int, timeout_ms: int = 1000) -> bytes: ...
    def write(self, data: bytes) -> None: ...
    def close(self) -> None: ...


def pack_frame(cmd: int, payload: bytes = b"", magic: bytes = FRAME_MAGIC_V4) -> bytes:
    crc = zlib.crc32(payload) & 0xFFFFFFFF if payload else 0
    return struct.pack("<4sBII", magic, cmd, len(payload), crc) + payload


def read_exact(transport: ByteTransport, n: int, timeout_ms: int = 10000) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = transport.read(n - len(buf), timeout_ms=timeout_ms)
        if not chunk:
            raise TimeoutError(f"USB read timeout ({len(buf)}/{n} bytes)")
        buf.extend(chunk)
    return bytes(buf)


def read_frame(
    transport: ByteTransport,
    idle_timeout_ms: int = 500,
    magic: bytes = FRAME_MAGIC_V4,
) -> tuple[int, bytes] | None:
    """Scan for SPV5/SPV4 magic and decode one CRC32-verified frame. Returns None on idle poll."""
    matched = 0
    while matched < 4:
        b = transport.read(1, timeout_ms=idle_timeout_ms if matched == 0 else 2000)
        if not b:
            if matched == 0:
                return None
            raise TimeoutError("Incomplete frame magic")
        byte = b[0]
        if byte == magic[matched]:
            matched += 1
        else:
            matched = 1 if byte == magic[0] else 0

    hdr = read_exact(transport, 9, timeout_ms=3000)
    cmd, payload_len, expected_crc = struct.unpack("<BII", hdr)
    if payload_len > MAX_FRAME_BYTES:
        raise ValueError(f"Frame payload too large: {payload_len}")

    payload = read_exact(transport, payload_len, timeout_ms=15000) if payload_len else b""
    actual_crc = zlib.crc32(payload) & 0xFFFFFFFF if payload else 0
    if actual_crc != expected_crc:
        raise ValueError(f"CRC mismatch: got 0x{actual_crc:08x}, expected 0x{expected_crc:08x}")
    return cmd, payload


def capture_uvc_jpeg(uvc_index: int = 0, hd: bool = False) -> bytes:
    """Grab one crisp JPEG frame from the pen's USB UVC autofocus camera (via OpenCV)."""
    if server.MOCK_MODE:
        img = Image.new("RGB", (2592 if hd else 1600, 1944 if hd else 1200), (248, 248, 244))
        buf = io.BytesIO()
        img.save(buf, format="JPEG", quality=85)
        return buf.getvalue()

    try:
        import cv2
    except ImportError as exc:
        raise RuntimeError("Install opencv-python (`pip install opencv-python`) to grab UVC camera frames") from exc

    cap = cv2.VideoCapture(uvc_index)
    if not cap.isOpened():
        raise RuntimeError(f"Cannot open UVC camera index {uvc_index}")
    try:
        cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*"MJPG"))
        cap.set(cv2.CAP_PROP_FRAME_WIDTH, 2592 if hd else 1600)
        cap.set(cv2.CAP_PROP_FRAME_HEIGHT, 1944 if hd else 1200)
        cap.set(cv2.CAP_PROP_AUTOFOCUS, 1)
        # Warm up 4 frames (~0.35s) so UVC auto-exposure & autofocus settle
        frame = None
        for _ in range(5):
            ok, f = cap.read()
            if ok:
                frame = f
            time.sleep(0.06)
        if frame is None:
            raise RuntimeError("UVC camera returned empty frame")
        ok, enc = cv2.imencode(".jpg", frame, [int(cv2.IMWRITE_JPEG_QUALITY), 88])
        if not ok:
            raise RuntimeError("JPEG encode failed")
        return bytes(enc.tobytes())
    finally:
        cap.release()


async def handle_frame(
    cmd: int,
    payload: bytes,
    *,
    mode: str = "v4",
    uvc_grabber: Callable[[bool], bytes] | None = None,
) -> tuple[int, bytes]:
    is_v5 = mode == "v5"
    if cmd == CMD_PING:
        tag = f"OK|{server.VLM_MODEL[:14]}"
        return CMD_PONG, tag.encode("utf-8")

    if cmd == CMD_TRIGGER_CAPTURE:
        font_size = max(10, min(16, payload[0])) if len(payload) >= 1 else 14
        hd = bool(payload[1]) if len(payload) >= 2 else False
        try:
            grab = uvc_grabber or (lambda is_hd: capture_uvc_jpeg(0, is_hd))
            jpg = grab(hd)
            blob, elapsed_ms, text_len = await server.process_capture_jpeg(
                jpg,
                font_size=font_size,
                rotate=server.DEFAULT_ROTATE_DEG,
                width=server.OLED_W,
                magic=server.OLED_MAGIC,
                min_h=32,
            )
            print(f"[V5 UVC CAPTURE] {len(jpg)//1024}KB -> {text_len} chars in {elapsed_ms}ms (OLEB {len(blob)}B)")
            return CMD_OLEB_OK, blob
        except Exception as exc:  # noqa: BLE001
            return CMD_ERR, str(exc).encode("ascii", errors="replace")[:20]

    if cmd == CMD_CAPTURE:
        if len(payload) < 2:
            return CMD_ERR, b"Missing capture meta"
        font_size = max(10, min(20, payload[0]))
        rotate = ROTATE_MAP.get(payload[1], server.DEFAULT_ROTATE_DEG)
        jpg = payload[2:]
        try:
            blob, elapsed_ms, text_len = await server.process_capture_jpeg(
                jpg, font_size=font_size, rotate=rotate
            )
            print(f"[V4 CAPTURE] {len(jpg)//1024}KB -> {text_len} chars in {elapsed_ms}ms (PENB {len(blob)}B)")
            return CMD_PENB_OK, blob
        except Exception as exc:  # noqa: BLE001
            return CMD_ERR, str(exc).encode("ascii", errors="replace")[:40]

    if cmd == CMD_RENDER:
        font_size = max(10, min(16 if is_v5 else 20, payload[0])) if payload else (14 if is_v5 else 16)
        if is_v5:
            blob = server.render_cached_bitmap(font_size=font_size, width=server.OLED_W, magic=server.OLED_MAGIC, min_h=32)
            print(f"[V5 RENDER] font={font_size}px -> OLEB {len(blob)}B")
            return CMD_OLEB_OK, blob
        blob = server.render_cached_bitmap(font_size=font_size)
        print(f"[V4 RENDER] font={font_size}px -> PENB {len(blob)}B")
        return CMD_PENB_OK, blob

    return CMD_ERR, f"Unknown cmd 0x{cmd:02x}".encode("utf-8")


# ======================== Transport 1: PC / Serial (pyserial) ========================

class SerialTransport:
    def __init__(self, port: str, baud: int = 921600) -> None:
        import serial

        self._ser = serial.Serial(port, baudrate=baud, timeout=0.5, write_timeout=10.0)
        # Assert DTR/RTS so ESP32-S3 native USB CDC immediately flushes TX buffers
        self._ser.dtr = True
        self._ser.rts = True

    def read(self, n: int, timeout_ms: int = 1000) -> bytes:
        self._ser.timeout = max(0.05, timeout_ms / 1000.0)
        return self._ser.read(n)

    def write(self, data: bytes) -> None:
        self._ser.write(data)
        self._ser.flush()

    def close(self) -> None:
        self._ser.close()


def auto_find_esp32_port() -> str:
    from serial.tools import list_ports

    ports = list(list_ports.comports())
    for p in ports:
        if p.vid in (0x303A, 0x2E8A):  # Espressif (ESP32-C3/S3) or Raspberry Pi RP2040 native USB VID
            return p.device
    for p in ports:
        if p.vid in (0x1A86, 0x10C4):  # CH340 / CP2102 USB-UART bridge fallback
            return p.device
    avail = ", ".join(f"{p.device}({p.description})" for p in ports) or "none"
    raise RuntimeError(f"No ESP32-C3/S3/RP2040 USB port found (available: {avail}). Pass --port explicitly.")


# ======================== Transport 2: Android vivo S60 Termux (libusb fd, No Root) ========================

def parse_cdc_endpoints(cfg_desc: bytes) -> tuple[int, int, int, int]:
    """Parse raw USB 2.0 Config Descriptor bytes -> (comm_if, data_if, ep_in, ep_out)."""
    comm_if = 0
    data_if = 1
    ep_in = 0
    ep_out = 0
    cur_if = -1
    cur_class = -1
    i = 0
    while i + 2 <= len(cfg_desc):
        b_len = cfg_desc[i]
        b_type = cfg_desc[i + 1]
        if b_len < 2 or i + b_len > len(cfg_desc):
            break
        if b_type == 0x04 and b_len >= 9:  # Interface Descriptor
            cur_if = cfg_desc[i + 2]
            cur_class = cfg_desc[i + 5]
            if cur_class == 0x02:
                comm_if = cur_if
            elif cur_class == 0x0A:
                data_if = cur_if
        elif b_type == 0x05 and b_len >= 7 and cur_class == 0x0A:  # Bulk Endpoint on CDC Data interface
            ep_addr = cfg_desc[i + 2]
            ep_attr = cfg_desc[i + 3] & 0x03
            if ep_attr == 0x02:  # Bulk
                if ep_addr & 0x80:
                    ep_in = ep_addr
                else:
                    ep_out = ep_addr
        i += b_len
    if not ep_in or not ep_out:
        # Fallback for ESP32-C3/S3 Hardware USB-Serial/JTAG defaults (0x82/0x02)
        print("[WARN] CDC descriptor missing bulk endpoints; falling back to 0x82/0x02", file=sys.stderr)
        return comm_if, data_if, 0x82, 0x02
    return comm_if, data_if, ep_in, ep_out


class TermuxUsbTransport:
    """Zero-root Android Termux transport wrapping termux-usb fd via libusb-1.0."""

    def __init__(self, fd: int) -> None:
        lib_name = ctypes.util.find_library("usb-1.0") or "libusb-1.0.so"
        self._lib = ctypes.CDLL(lib_name)
        self._ctx = ctypes.c_void_p()
        self._handle = ctypes.c_void_p()
        self._rx_buf = bytearray()

        # LIBUSB_OPTION_NO_DEVICE_DISCOVERY (2) is required on non-root Android before libusb_init
        self._lib.libusb_set_option.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self._lib.libusb_set_option(None, 2)

        if self._lib.libusb_init(ctypes.byref(self._ctx)) != 0:
            raise RuntimeError("libusb_init failed")

        self._lib.libusb_wrap_sys_device.argtypes = [ctypes.c_void_p, ctypes.c_ssize_t, ctypes.POINTER(ctypes.c_void_p)]
        if self._lib.libusb_wrap_sys_device(self._ctx, fd, ctypes.byref(self._handle)) != 0:
            raise RuntimeError(f"libusb_wrap_sys_device failed for fd={fd}")

        self._lib.libusb_control_transfer.argtypes = [
            ctypes.c_void_p, ctypes.c_uint8, ctypes.c_uint8, ctypes.c_uint16, ctypes.c_uint16,
            ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint,
        ]
        self._lib.libusb_bulk_transfer.argtypes = [
            ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p, ctypes.c_int,
            ctypes.POINTER(ctypes.c_int), ctypes.c_uint,
        ]
        self._lib.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self._lib.libusb_detach_kernel_driver.argtypes = [ctypes.c_void_p, ctypes.c_int]

        # Read standard USB Configuration Descriptor (ABI-safe raw bytes) to find CDC Bulk IN/OUT
        desc_buf = (ctypes.c_ubyte * 512)()
        n = self._lib.libusb_control_transfer(self._handle, 0x80, 0x06, 0x0200, 0, desc_buf, 512, 1000)
        cfg_bytes = bytes(desc_buf[:n]) if n > 0 else b""
        self._comm_if, self._data_if, self._ep_in, self._ep_out = parse_cdc_endpoints(cfg_bytes)

        for iface in (self._comm_if, self._data_if):
            self._lib.libusb_detach_kernel_driver(self._handle, iface)
            rc = self._lib.libusb_claim_interface(self._handle, iface)
            if rc != 0:
                raise OSError(f"libusb_claim_interface({iface}) failed: {rc}")

        # CDC SET_CONTROL_LINE_STATE: assert DTR=1, RTS=1 so ESP32-C3/S3 USB CDC transmits
        self._lib.libusb_control_transfer(self._handle, 0x21, 0x22, 0x0003, self._comm_if, None, 0, 1000)
        print(f"[TERMUX-USB] fd={fd} ready (if={self._comm_if}/{self._data_if}, IN=0x{self._ep_in:02x}, OUT=0x{self._ep_out:02x})")

    def read(self, n: int, timeout_ms: int = 1000) -> bytes:
        zero_reads = 0
        while len(self._rx_buf) < n:
            pkt = (ctypes.c_ubyte * 4096)()
            transferred = ctypes.c_int(0)
            rc = self._lib.libusb_bulk_transfer(
                self._handle, self._ep_in, pkt, len(pkt), ctypes.byref(transferred), timeout_ms
            )
            if transferred.value > 0:
                zero_reads = 0
                self._rx_buf.extend(bytes(pkt[:transferred.value]))
            elif rc == -7:  # LIBUSB_ERROR_TIMEOUT
                break
            elif rc == 0:
                zero_reads += 1
                if zero_reads >= 3:
                    break
            else:
                raise OSError(f"libusb bulk IN error {rc}")
        out = bytes(self._rx_buf[:n])
        del self._rx_buf[:len(out)]
        return out

    def write(self, data: bytes) -> None:
        view = memoryview(data)
        sent = 0
        while sent < len(data):
            chunk = bytes(view[sent : sent + 4096])
            buf = (ctypes.c_ubyte * len(chunk)).from_buffer_copy(chunk)
            transferred = ctypes.c_int(0)
            rc = self._lib.libusb_bulk_transfer(
                self._handle, self._ep_out, buf, len(chunk), ctypes.byref(transferred), 5000
            )
            if rc != 0:
                raise OSError(f"libusb bulk OUT error {rc}")
            if transferred.value <= 0:
                raise OSError("libusb bulk OUT stalled (0 bytes transferred)")
            sent += transferred.value

    def close(self) -> None:
        if self._handle:
            self._lib.libusb_close(self._handle)
            self._handle = ctypes.c_void_p()
        if self._ctx:
            self._lib.libusb_exit(self._ctx)
            self._ctx = ctypes.c_void_p()


async def serve_loop(
    transport: ByteTransport,
    *,
    mode: str = "v5",
    uvc_index: int = 0,
    reconnect: Callable[[], ByteTransport] | None = None,
) -> None:
    magic = FRAME_MAGIC_V5 if mode == "v5" else FRAME_MAGIC_V4
    font_path = server.resolve_font_path()
    print(f"[{mode.upper()} BRIDGE] Model={server.VLM_MODEL} | Mock={server.MOCK_MODE} | Font={font_path or 'MISSING_CJK_FONT!'}")
    if font_path is None:
        print("[WARN] No CJK font found; place a .ttf/.otf pixel font in pc_server/fonts/ to avoid garbled Chinese on OLED.")
    print(f"[{mode.upper()} BRIDGE] Listening for {magic.decode()} frames (Ctrl+C to stop)...")
    grabber = lambda hd: capture_uvc_jpeg(uvc_index, hd)
    try:
        while True:
            try:
                frame = read_frame(transport, idle_timeout_ms=500, magic=magic)
                if frame is None:
                    continue
                cmd, payload = frame
                resp_cmd, resp_payload = await handle_frame(cmd, payload, mode=mode, uvc_grabber=grabber)
                transport.write(pack_frame(resp_cmd, resp_payload, magic=magic))
            except (TimeoutError, ValueError) as exc:
                print(f"[WARN] Frame dropped: {exc}")
            except OSError as exc:
                print(f"[WARN] USB disconnected: {exc}")
                try:
                    transport.close()
                except Exception:
                    pass
                if reconnect is None:
                    break
                while True:
                    await asyncio.sleep(2.0)
                    try:
                        transport = reconnect()
                        print("[SERIAL] Reconnected.")
                        break
                    except Exception as rec_exc:
                        print(f"[WARN] Waiting for USB reconnect ({rec_exc})...")
            except KeyboardInterrupt:
                break
    finally:
        try:
            transport.close()
        except Exception:
            pass


def main() -> None:
    parser = argparse.ArgumentParser(description="AI Smart Pen V5/V4 USB-C OTG Bridge")
    parser.add_argument("--mode", choices=["v5", "v4"], default="v5", help="Protocol mode: v5 (UVC + 128x32 OLED) or v4")
    parser.add_argument("--uvc-index", type=int, default=0, help="UVC camera index for V5 mode (default: 0)")
    parser.add_argument("--port", help="Serial port (e.g. COM5 or /dev/ttyACM0); omit to auto-detect ESP32")
    parser.add_argument("--termux-fd", type=int, help="USB file descriptor passed by termux-usb -r -e")
    args = parser.parse_args()

    reconnect_fn: Callable[[], ByteTransport] | None = None
    if args.termux_fd is not None:
        transport: ByteTransport = TermuxUsbTransport(args.termux_fd)
    else:
        port = args.port or auto_find_esp32_port()
        print(f"[SERIAL] Opening {port}...")
        transport = SerialTransport(port)
        reconnect_fn = lambda: SerialTransport(args.port or auto_find_esp32_port())

    asyncio.run(serve_loop(transport, mode=args.mode, uvc_index=args.uvc_index, reconnect=reconnect_fn))


if __name__ == "__main__":
    main()
