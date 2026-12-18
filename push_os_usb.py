"""
Push OS .bin files AND GAMES/APPS asset folders directly onto the device's internal TF card over USB!
Usage:
    python push_os_usb.py [--port COM12] [--format] sd_card_ready/OS/01_xxx.bin
    python push_os_usb.py --sync-all           # Auto-detect COM port, sync OS/ + GAMES/ + APPS/ incrementally!
    python push_os_usb.py --sync-games         # Sync sd_card_ready/GAMES & sd_card_ready/APPS incrementally!
"""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path
import serial
import serial.tools.list_ports

ROOT = Path(__file__).resolve().parent


def find_esp32s3_port() -> str:
    for p in serial.tools.list_ports.comports():
        hwid = (p.hwid or "").upper()
        if "303A:1001" in hwid or "VID:PID=303A" in hwid:
            return p.device
    return ""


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


def stat_remote(ser: serial.Serial, rel_path: str) -> int:
    """Returns remote file size in bytes, or -1 if missing/unsupported."""
    ser.reset_input_buffer()
    ser.write(f"MB_STAT {rel_path}\n".encode("utf-8"))
    ser.flush()
    line = read_line(ser, timeout=3.0)
    if line.startswith("EXISTS "):
        try:
            return int(line.split()[1])
        except ValueError:
            return -1
    return -1


def stream_file(ser: serial.Serial, fpath: Path, cmd: str, label: str):
    size = fpath.stat().st_size
    print(f"Sending {label} ({size / (1024*1024):.2f} MB) ...", flush=True)

    ser.reset_input_buffer()
    ser.write(f"{cmd}\n".encode("utf-8"))
    ser.flush()

    while True:
        line = read_line(ser, timeout=10.0)
        if line == "READY":
            break
        if line.startswith("ERR"):
            raise RuntimeError(f"Device rejected {label}: {line}")
        if not line:
            raise RuntimeError("No READY from device")

    chunk_size = 8192
    off = 0
    t0 = time.time()
    last_pct = -1

    with fpath.open("rb") as fh:
        while off < size:
            chunk = fh.read(chunk_size)
            if not chunk:
                break
            crc = zlib.crc32(chunk) & 0xFFFFFFFF
            hdr = struct.pack("<II", len(chunk), crc)

            for _ in range(5):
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
            pct = int(off * 100 / size) if size > 0 else 100
            if pct >= last_pct + 10 or off == size:
                last_pct = pct
                elapsed = max(0.01, time.time() - t0)
                kbps = (off / 1024.0) / elapsed
                print(f"  {pct:3d}% ({off}/{size} B, {kbps:.1f} KB/s)", flush=True)

    while True:
        line = read_line(ser, timeout=10.0)
        if line == "DONE":
            print(f"OK: {label} saved to SD card!", flush=True)
            return
        if line.startswith("ERR"):
            raise RuntimeError(f"Finish failed: {line}")
        if not line:
            raise RuntimeError("No DONE from device")


def push_file(ser: serial.Serial, fpath: Path):
    size = fpath.stat().st_size
    name = fpath.name
    stream_file(ser, fpath, f"MB_PUT {name} {size}", f"SD:/OS/{name}")


def push_path(ser: serial.Serial, fpath: Path, rel_path: str, force: bool = False):
    rel_posix = rel_path.replace("\\", "/")
    if " " in rel_posix:
        raise RuntimeError(f"Path must not contain spaces: {rel_posix}")
    size = fpath.stat().st_size
    if not force:
        remote_sz = stat_remote(ser, rel_posix)
        if remote_sz == size:
            print(f"SKIP (up-to-date): SD:/{rel_posix} ({size} B)", flush=True)
            return
    stream_file(ser, fpath, f"MB_PUT_PATH {rel_posix} {size}", f"SD:/{rel_posix}")


def sync_folder(ser: serial.Serial, local_dir: Path, remote_prefix: str, force: bool = False):
    if not local_dir.exists():
        return
    files = sorted(p for p in local_dir.rglob("*") if p.is_file() and not p.name.startswith("."))
    if not files:
        return
    print(f"Syncing {len(files)} file(s) from {local_dir} -> SD:/{remote_prefix}/ ...", flush=True)
    for f in files:
        rel = f"{remote_prefix}/{f.relative_to(local_dir).as_posix()}"
        push_path(ser, f, rel, force=force)


def boot_os(ser: serial.Serial, os_name: str):
    print(f"Auto-flashing and rebooting directly into {os_name} ...", flush=True)
    ser.reset_input_buffer()
    ser.write(f"MB_BOOT {os_name}\n".encode("utf-8"))
    ser.flush()
    line = read_line(ser, timeout=5.0)
    if line == "BOOTING":
        print(f"OK: Device is switching to {os_name} and rebooting into it now!", flush=True)
    elif line.startswith("ERR"):
        print(f"Warning: Auto-boot rejected by device: {line}", flush=True)
    else:
        print("Note: Device did not confirm MB_BOOT (older launcher or already rebooting).", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default=None, help="COM port (auto-detects ESP32-S3 if omitted)")
    p.add_argument("--format", action="store_true", help="Format TF card to FAT32 before pushing")
    p.add_argument("--sync-games", action="store_true", help="Incrementally sync sd_card_ready/GAMES & APPS")
    p.add_argument("--sync-all", action="store_true", help="Incrementally sync sd_card_ready/OS, GAMES & APPS")
    p.add_argument("--force", action="store_true", help="Overwrite even if file size matches on TF card")
    p.add_argument("--no-boot", action="store_true", help="Do not auto-switch and reboot into pushed OS")
    p.add_argument("--boot", default=None, help="Explicit OS filename to switch & reboot into")
    p.add_argument("files", nargs="*", type=Path)
    args = p.parse_args()

    port = args.port or find_esp32s3_port()
    if not port:
        sys.exit("No ESP32-S3 COM port found! Connect USB or pass --port COMx.")

    last_pushed_os = None
    ser = serial.Serial(port, 115200, timeout=0.2)
    try:
        if not ping(ser):
            sys.exit(f"Device on {port} is not in TOY OS Launcher! Hold Button A while powering on first.")
        print(f"Connected to TOY OS Launcher on {port}!", flush=True)
        if args.format:
            format_sd(ser)
        for f in args.files:
            if not f.exists():
                sys.exit(f"File not found: {f}")
            push_file(ser, f)
            if f.suffix.lower() == ".bin":
                last_pushed_os = f.name
        if args.sync_all:
            os_dir = ROOT / "sd_card_ready" / "OS"
            if os_dir.exists():
                for f in sorted(os_dir.glob("*.bin")):
                    rel = f"OS/{f.name}"
                    old_sz = stat_remote(ser, rel) if not args.force else -1
                    push_path(ser, f, rel, force=args.force)
                    if old_sz != f.stat().st_size:
                        last_pushed_os = f.name
            sync_folder(ser, ROOT / "sd_card_ready" / "GAMES", "GAMES", force=args.force)
            sync_folder(ser, ROOT / "sd_card_ready" / "APPS", "APPS", force=args.force)
        elif args.sync_games:
            sync_folder(ser, ROOT / "sd_card_ready" / "GAMES", "GAMES", force=args.force)
            sync_folder(ser, ROOT / "sd_card_ready" / "APPS", "APPS", force=args.force)

        target_boot = args.boot or (None if args.no_boot else last_pushed_os)
        if target_boot:
            boot_os(ser, target_boot)
    finally:
        ser.close()


if __name__ == "__main__":
    main()
