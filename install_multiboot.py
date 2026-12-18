"""
Pocket MultiBoot Installer for Badge-5 LCD v2 (ESP32-S3 N16R8, 16MB Flash).

Non-destructive by default:
  Flashes ONLY bootloader (0x0), partition-table (0x8000), and launcher (0xe70000),
  preserving your existing Pocket OS in ota_0 and all NVS / journal / saves / packages!
"""
import argparse
import hashlib
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
BOOTLOADER = BUILD / "bootloader" / "bootloader.bin"
PART_TABLE = BUILD / "partition_table" / "partition-table.bin"
LAUNCHER = BUILD / "pocket_multiboot.bin"

POCKET_OFFSET = 0x20000
POCKET_SIZE = 2111968
POCKET_SHA256 = "6b384ab36d450eb94806d75154ed8899248077988c46e23b353e7c8468b1d2e1"


def cmd_extract_pocket(factory_bin: Path, out_dir: Path):
    if not factory_bin.exists():
        sys.exit(f"Factory image not found: {factory_bin}")
    raw = factory_bin.read_bytes()
    if len(raw) < POCKET_OFFSET + POCKET_SIZE:
        sys.exit("Factory image too small")
    app = raw[POCKET_OFFSET:POCKET_OFFSET + POCKET_SIZE]
    sha = hashlib.sha256(app).hexdigest()
    if sha != POCKET_SHA256:
        print(f"Warning: SHA256 mismatch (got {sha}), still writing extracted app.")
    os_dir = out_dir / "OS"
    os_dir.mkdir(parents=True, exist_ok=True)
    dst = os_dir / "01_PocketOS.bin"
    dst.write_bytes(app)
    print(f"OK: Extracted {dst} ({len(app)} bytes, SHA256={sha[:16]}...)")
    print("Copy the 'OS' folder to the root of your FAT32 SD card!")


def cmd_install(port: str, baud: int, do_backup: bool, also_pocket: Path | None):
    for f in (BOOTLOADER, PART_TABLE, LAUNCHER):
        if not f.exists():
            sys.exit(f"Missing build artifact: {f}\nRun 'idf.py build' first.")

    if LAUNCHER.stat().st_size > 0x190000:
        sys.exit(f"Launcher too large ({LAUNCHER.stat().st_size} > 1638400 bytes)")

    esptool_base = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "--port", port, "--baud", str(baud)]

    if do_backup:
        backup_dir = Path.home() / "Pocket-Backups" / "multiboot"
        backup_dir.mkdir(parents=True, exist_ok=True)
        bpath = backup_dir / f"backup-{time.strftime('%Y%m%d-%H%M%S')}.bin"
        print(f"[1/2] Backing up full 16MB flash to {bpath} ...")
        subprocess.check_call(esptool_base + ["read_flash", "0x0", "0x1000000", str(bpath)])
        print("Backup complete!")

    flash_args = [
        "write_flash",
        "--flash_mode", "dio",
        "--flash_freq", "40m",
        "--flash_size", "16MB",
        "0x0", str(BOOTLOADER),
        "0x8000", str(PART_TABLE),
        "0xe70000", str(LAUNCHER),
    ]
    if also_pocket:
        if not also_pocket.exists():
            sys.exit(f"Pocket OS bin not found: {also_pocket}")
        flash_args += ["0x20000", str(also_pocket)]

    print("Flashing Pocket MultiBoot (bootloader + partition-table + launcher)...")
    subprocess.check_call(esptool_base + flash_args)
    print("\n=== Pocket MultiBoot Installed! ===")
    print("Normal boot:          Boots your current active OS (ota_0).")
    print("Enter MultiBoot menu: Hold Button A (GPIO 1) for 1 second while powering on / resetting.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)

    ex = sub.add_parser("extract-pocket", help="Extract 01_PocketOS.bin from factory-16MB.bin")
    ex.add_argument("--factory", type=Path, required=True, help="Path to factory-16MB.bin")
    ex.add_argument("--out", type=Path, default=ROOT / "sd_card_ready", help="Output folder")

    ins = sub.add_parser("install", help="Flash MultiBoot bootloader & launcher to COM port")
    ins.add_argument("--port", required=True, help="Serial port (e.g. COM12)")
    ins.add_argument("--baud", type=int, default=460800, help="Baud rate (default 460800)")
    ins.add_argument("--backup", action="store_true", help="Backup full 16MB flash before writing")
    ins.add_argument("--also-flash-pocket", type=Path, default=None, help="Also flash Pocket OS .bin to ota_0")

    args = p.parse_args()
    if args.cmd == "extract-pocket":
        cmd_extract_pocket(args.factory, args.out)
    elif args.cmd == "install":
        cmd_install(args.port, args.baud, args.backup, args.also_flash_pocket)


if __name__ == "__main__":
    main()
