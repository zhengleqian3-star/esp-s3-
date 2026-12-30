"""
Push OS .bin files AND GAMES/APPS asset folders directly onto the device's internal TF card over USB!
Usage:
    python push_os_usb.py [--port COM12] [--format] sd_card_ready/OS/01_xxx.bin
    python push_os_usb.py --sync-all           # Auto-detect COM port, sync OS/ + GAMES/ + APPS/ incrementally!
    python push_os_usb.py --sync-games         # Sync sd_card_ready/GAMES & sd_card_ready/APPS incrementally!
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path
import serial
import serial.tools.list_ports

ROOT = Path(__file__).resolve().parent
MULTIBOOT_FLAG_ADDR = "0x00e6f000"
MULTIBOOT_FLAG_MAGIC = b"MBOO"


def find_esptool_python() -> str:
    """Return a python executable that has esptool installed."""
    try:
        r = subprocess.run([sys.executable, "-c", "import esptool"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode == 0:
            return sys.executable
    except OSError:
        pass
    home = Path.home()
    for p in sorted((home / ".espressif" / "python_env").glob("*/Scripts/python.exe"), reverse=True):
        if p.exists():
            return str(p)
    return sys.executable


def auto_enter_launcher(port: str) -> bool:
    """Hands-free: write one-shot 'MBOO' flag at 0x00e6f000 via esptool and hard-reset into launcher."""
    print(f"Device on {port} is not in launcher yet -> auto-entering TOY OS Launcher (hands-free)...", flush=True)
    tmp_path = None
    try:
        with tempfile.NamedTemporaryFile(delete=False, suffix=".bin") as tf:
            tf.write(MULTIBOOT_FLAG_MAGIC)
            tmp_path = tf.name
        esptool_py = find_esptool_python()
        cmd = [
            esptool_py, "-m", "esptool",
            "--chip", "esp32s3",
            "-p", port,
            "-b", "460800",
            "--before", "default_reset",
            "--after", "hard_reset",
            "write_flash",
            MULTIBOOT_FLAG_ADDR, tmp_path,
        ]
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if res.returncode != 0:
            print(f"Auto-enter esptool failed:\n{res.stdout}", flush=True)
            return False
        print("Rebooting into TOY OS Launcher...", flush=True)
        time.sleep(2.4)
        return True
    finally:
        if tmp_path and os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass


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


def open_serial_no_reset(port: str, timeout: float = 0.2) -> serial.Serial:
    """Open ESP32-S3 USB Serial/JTAG WITHOUT toggling DTR/RTS (prevents accidental reboot back to old OS!)."""
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = timeout
    ser.write_timeout = 5.0
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def ping(ser: serial.Serial, retries: int = 12) -> bool:
    old_wt = ser.write_timeout
    try:
        ser.write_timeout = 0.5
        ser.reset_input_buffer()
        for _ in range(retries):
            ser.write(b"MB_PING\n")
            ser.flush()
            for _ in range(10):
                line = read_line(ser, timeout=0.5)
                if line == "MB_PONG":
                    return True
                if not line:
                    break
        return False
    except (serial.SerialTimeoutException, serial.SerialException):
        return False
    finally:
        try:
            ser.write_timeout = old_wt
        except Exception:
            pass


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


def validate_os_bin(fpath: Path):
    """Pre-flight guard: reject non-ASCII names, non-ESP32-S3 binaries, merged images, or > 14MB."""
    name = fpath.name
    if not name.isascii():
        raise RuntimeError(f"Refused non-ASCII OS filename (redline): {name}")
    size = fpath.stat().st_size
    if size < 4096 or size > 0x00E00000:
        raise RuntimeError(f"Refused OS image size {size} B (must be 4KB..14MB): {name}")
    hdr = fpath.read_bytes()[:288]
    magic = hdr[0]
    chip_id = struct.unpack_from("<H", hdr, 12)[0]
    app_magic = struct.unpack_from("<I", hdr, 32)[0]
    if magic != 0xE9 or chip_id != 0x0009 or app_magic != 0xABCD5432:
        raise RuntimeError(
            f"Refused invalid ESP32-S3 single-app image {name} "
            f"(magic=0x{magic:02X}, chip=0x{chip_id:04X}, app_desc=0x{app_magic:08X})"
        )


def push_file(ser: serial.Serial, fpath: Path):
    validate_os_bin(fpath)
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
    time.sleep(0.25)
    print(f"Auto-flashing and rebooting directly into {os_name} ...", flush=True)
    ser.reset_input_buffer()
    ser.write(f"MB_BOOT {os_name}\n".encode("utf-8"))
    ser.flush()
    line = read_line(ser, timeout=5.0)
    if line == "BOOTING":
        print(f"OK: Device is switching to {os_name} and rebooting into it now!", flush=True)
    elif line.startswith("ERR"):
        raise RuntimeError(f"Auto-boot rejected by device: {line}")
    else:
        raise RuntimeError("Device did not confirm MB_BOOT (check launcher version).")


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
    ser = open_serial_no_reset(port, timeout=0.2)
    in_launcher = False
    try:
        in_launcher = ping(ser, retries=3)
    finally:
        if not in_launcher:
            ser.close()

    if not in_launcher:
        if not auto_enter_launcher(port):
            sys.exit(f"Could not auto-enter launcher on {port}. Hold Button B (GPIO 48) while powering on and retry.")
        # Re-open serial port WITHOUT DTR/RTS reset (USB Serial/JTAG re-enumerates briefly after hard reset)
        ser = None
        for _ in range(20):
            try:
                ser = open_serial_no_reset(port, timeout=0.2)
                if ping(ser, retries=4):
                    in_launcher = True
                    break
                ser.close()
                ser = None
            except serial.SerialException:
                pass
            time.sleep(0.5)
        if not in_launcher or ser is None:
            sys.exit(f"Device on {port} did not respond after auto-reboot. Check bootloader update or hold Button B (GPIO 48).")

    try:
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
