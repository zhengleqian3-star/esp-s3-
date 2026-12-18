"""
Push OS .bin files directly onto COM12's internal TF card over USB (no card reader needed!).
Usage:
    python push_os_usb.py --port COM12 [--format] sd_card_ready/OS/01_PocketOS.bin sd_card_ready/OS/02_AIPassport.bin
"""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path
import serial


def read_line(ser: serial.Serial, timeout: float = 10.0) -> str:
    deadline = time.time() + timeout
    buf = bytearray()
    while time.time() < deadline:
        b = ser.read(1)
        if not b:
            continue
        if b == b"\r":
            continue
        if b == b"\n":
            return buf.decode("utf-8", errors="replace").strip()
        buf.extend(b)
    return ""


def ping(ser: serial.Serial) -> bool:
    ser.reset_input_buffer()
    for _ in range(5):
        ser.write(b"MB_PING\n")
        ser.flush()
        for _ in range(10):
            line = read_line(ser, timeout=0.5)
            if line == "MB_PONG":
                return True
            if not line:
                break
    return False


def format_sd(ser: serial.Serial):
    print("Formatting TF card to FAT32 inside device (please wait)...", flush=True)
    ser.reset_input_buffer()
    ser.write(b"MB_FORMAT\n")
    ser.flush()
    while True:
        line = read_line(ser, timeout=180.0)
        if not line:
            raise RuntimeError("Timeout waiting for MB_FORMAT")
        if line == "MB_OK":
            print("Format FAT32 OK!", flush=True)
            return
        if line.startswith("ERR"):
            raise RuntimeError(f"Format failed: {line}")
        print(f"  [dev] {line}", flush=True)


def push_file(ser: serial.Serial, fpath: Path):
    data = fpath.read_bytes()
    size = len(data)
    name = fpath.name
    print(f"Sending {name} ({size / (1024*1024):.2f} MB) -> SD:/OS/{name} ...", flush=True)

    ser.reset_input_buffer()
    ser.write(f"MB_PUT {name} {size}\n".encode("utf-8"))
    ser.flush()

    while True:
        line = read_line(ser, timeout=10.0)
        if line == "READY":
            break
        if line.startswith("ERR"):
            raise RuntimeError(f"Device rejected {name}: {line}")
        if not line:
            raise RuntimeError("No READY from device")

    chunk_size = 8192
    off = 0
    t0 = time.time()
    last_pct = -1

    while off < size:
        chunk = data[off:off + chunk_size]
        crc = zlib.crc32(chunk) & 0xFFFFFFFF
        hdr = struct.pack("<II", len(chunk), crc)

        for attempt in range(5):
            ser.write(hdr)
            ser.write(chunk)
            ser.flush()
            resp = read_line(ser, timeout=10.0)
            if resp == "ACK":
                break
            if resp == "NAK":
                print(f"  Retry chunk at {off}...", flush=True)
                continue
            raise RuntimeError(f"Unexpected response at {off}: {resp!r}")
        else:
            raise RuntimeError(f"Too many retries at {off}")

        off += len(chunk)
        pct = int(off * 100 / size)
        if pct >= last_pct + 10 or off == size:
            last_pct = pct
            elapsed = max(0.01, time.time() - t0)
            kbps = (off / 1024.0) / elapsed
            print(f"  {pct:3d}% ({off}/{size} B, {kbps:.1f} KB/s)", flush=True)

    while True:
        line = read_line(ser, timeout=10.0)
        if line == "DONE":
            print(f"OK: {name} saved to SD card!", flush=True)
            return
        if line.startswith("ERR"):
            raise RuntimeError(f"Finish failed: {line}")
        if not line:
            raise RuntimeError("No DONE from device")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default="COM12")
    p.add_argument("--format", action="store_true", help="Format TF card to FAT32 before pushing")
    p.add_argument("files", nargs="*", type=Path)
    args = p.parse_args()

    ser = serial.Serial(args.port, 115200, timeout=0.2)
    try:
        if not ping(ser):
            sys.exit("Device is not in Pocket MultiBoot! Hold Button A while resetting/powering on first.")
        print("Connected to Pocket MultiBoot over USB!", flush=True)
        if args.format:
            format_sd(ser)
        for f in args.files:
            if not f.exists():
                sys.exit(f"File not found: {f}")
            push_file(ser, f)
    finally:
        ser.close()


if __name__ == "__main__":
    main()
