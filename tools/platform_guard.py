#!/usr/bin/env python3
"""
Badge-5 LCD v2 Multi-OS Platform Guard (Zero external dependencies, Python 3 stdlib).
Inspired by hardware-boundary regression guards, tailored for pocket-multiboot & ESP32-S3 firmwares.

Checks:
  1. 16MB Multi-OS partition table redlines (nvs @ 0x9000, ota_0 @ 0x20000 14MB, launcher @ 0xe70000)
  2. 3-place launcher Chinese display-name sync (main/main.c <-> tf_fast_format.c <-> gen_cn_font.py <-> font_cn16.h, 0 missing glyphs)
  3. sd_card_ready/OS/*.bin image integrity (pure ASCII filename, magic=0xE9, ESP32-S3 chip_id=9, <= 14MB, not merged bootloader)
  4. Optional target firmware project audit (--project <dir>):
       - sdkconfig.defaults memory/PSRAM/LVGL/FATFS/Wi-Fi TCP_WND redlines
       - AAC1014 speaker voltage redline (pa_voltage=3.7f, warns on 5.0f)
       - USB plug/unplug detection redline (forbids usb_serial_jtag_is_connected())
       - Optional brand-leak scan (--forbid-brand word1,word2)

Usage:
  python tools/platform_guard.py
  python tools/platform_guard.py --project ../aipager-badge5 --forbid-brand folotoy,passport
  python tools/platform_guard.py --bin sd_card_ready/OS/12_AiPager.bin
"""
import argparse
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAX_OTA0_BYTES = 0x00E00000  # 14 MiB


class GuardReport:
    def __init__(self):
        self.errors: list[str] = []
        self.warnings: list[str] = []
        self.passed: list[str] = []

    def ok(self, msg: str):
        self.passed.append(msg)

    def warn(self, msg: str):
        self.warnings.append(msg)

    def fail(self, msg: str):
        self.errors.append(msg)


def parse_int(val: str) -> int:
    s = val.strip().lower()
    if s.endswith("k"):
        return int(s[:-1], 0) * 1024
    if s.endswith("m"):
        return int(s[:-1], 0) * 1024 * 1024
    return int(s, 0)


def check_partitions(part_path: Path, rep: GuardReport, label: str = "platform"):
    if not part_path.is_file():
        rep.fail(f"[{label}] Missing partitions.csv: {part_path}")
        return
    parts = {}
    for raw in part_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        cols = [c.strip() for c in line.split(",")]
        if len(cols) >= 5:
            parts[cols[0]] = (cols[1], cols[2], parse_int(cols[3]), parse_int(cols[4]))

    expected = {
        "nvs": (0x9000, 0x6000),
        "ota_0": (0x20000, MAX_OTA0_BYTES),
        "launcher": (0xE70000, 0x190000),
    }
    bad = False
    for name, (exp_off, exp_sz) in expected.items():
        if name not in parts:
            rep.fail(f"[{label}] partitions.csv missing mandatory partition '{name}'")
            bad = True
            continue
        _, _, off, sz = parts[name]
        if off != exp_off or sz != exp_sz:
            rep.fail(f"[{label}] partitions.csv '{name}' mismatch: got 0x{off:x}/0x{sz:x}, expected 0x{exp_off:x}/0x{exp_sz:x}")
            bad = True
    for forbidden in ("spiffs", "storage", "companion"):
        if forbidden in parts:
            rep.fail(f"[{label}] partitions.csv contains forbidden private Flash partition '{forbidden}' (use TF card /sdcard/APPS/ instead)")
            bad = True
    if not bad:
        rep.ok(f"[{label}] partitions.csv verified (nvs@0x9000, ota_0@0x20000 14MB, launcher@0xe70000)")


def extract_display_cn_names(c_path: Path) -> set[str]:
    txt = c_path.read_text(encoding="utf-8", errors="ignore")
    m = re.search(r"format_os_display_name\s*\([^)]*\)\s*\{(.*?)\n\}", txt, re.S)
    if not m:
        return set()
    return set(re.findall(r'cn\s*=\s*"([^"]+)"', m.group(1)))


def check_launcher_name_and_font_sync(rep: GuardReport):
    main_c = ROOT / "main" / "main.c"
    tff_c = ROOT / "reference" / "tf_fast_format" / "tf_fast_format.c"
    gen_py = ROOT / "gen_cn_font.py"
    font_h = ROOT / "main" / "font_cn16.h"

    for p in (main_c, tff_c, gen_py, font_h):
        if not p.is_file():
            rep.fail(f"[launcher] Missing required sync file: {p.relative_to(ROOT)}")
            return

    names_main = extract_display_cn_names(main_c)
    names_tff = extract_display_cn_names(tff_c)
    if names_main != names_tff:
        only_main = sorted(names_main - names_tff)
        only_tff = sorted(names_tff - names_main)
        rep.fail(f"[launcher] Display name mismatch! main.c only={only_main}, tf_fast_format.c only={only_tff}")
    else:
        rep.ok(f"[launcher] main.c <-> tf_fast_format.c display names in sync ({len(names_main)} OS names)")

    gen_txt = gen_py.read_text(encoding="utf-8", errors="ignore")
    font_txt = font_h.read_text(encoding="utf-8", errors="ignore")
    font_codes = {int(h, 16) for h in re.findall(r"\{\s*0x([0-9A-Fa-f]{4})\s*,", font_txt)}

    missing_in_gen = [n for n in sorted(names_main) if f'"{n}"' not in gen_txt]
    if missing_in_gen:
        rep.fail(f"[launcher] OS names missing from gen_cn_font.py UI_TEXTS: {missing_in_gen}")

    needed_chars = {ch for name in names_main for ch in name if ord(ch) >= 0x80}
    missing_glyphs = sorted(ch for ch in needed_chars if ord(ch) not in font_codes)
    if missing_glyphs:
        rep.fail(f"[launcher] Missing CJK glyphs in main/font_cn16.h: {''.join(missing_glyphs)} (re-run gen_cn_font.py)")
    else:
        rep.ok(f"[launcher] font_cn16.h covers all {len(needed_chars)} OS display CJK glyphs (missing=0, total={len(font_codes)})")


def check_os_bin(bin_path: Path, rep: GuardReport):
    name = bin_path.name
    if not name.isascii():
        rep.fail(f"[bin] Non-ASCII filename forbidden in /OS/: {name}")
        return
    if not bin_path.is_file():
        rep.fail(f"[bin] File not found: {bin_path}")
        return
    size = bin_path.stat().st_size
    if size < 4096:
        rep.fail(f"[bin] {name} too small ({size} B)")
        return
    if size > MAX_OTA0_BYTES:
        rep.fail(f"[bin] {name} exceeds 14MB ota_0 limit ({size} > {MAX_OTA0_BYTES})")
        return

    hdr = bin_path.read_bytes()[:288]
    magic = hdr[0]
    chip_id = struct.unpack_from("<H", hdr, 12)[0]
    if magic != 0xE9:
        rep.fail(f"[bin] {name} invalid ESP image magic 0x{magic:02X} (expected 0xE9; is it a merged image?)")
        return
    if chip_id != 0x0009:
        rep.fail(f"[bin] {name} chip_id=0x{chip_id:04X} is NOT ESP32-S3 (0x0009)")
        return
    # Verify esp_app_desc_t magic (0xABCD5432) at offset 32 (24B image header + 8B segment header)
    app_magic = struct.unpack_from("<I", hdr, 32)[0]
    if app_magic != 0xABCD5432:
        rep.fail(f"[bin] {name} missing esp_app_desc magic (0x{app_magic:08X} != 0xABCD5432; bootloader or non-app image?)")
        return
    proj_name = hdr[80:112].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    rep.ok(f"[bin] {name}: ESP32-S3 app '{proj_name}' ({size / (1024*1024):.2f} MB <= 14 MB)")


def parse_sdkconfig(path: Path) -> dict[str, str]:
    cfg = {}
    for raw in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "=" in line:
            k, v = line.split("=", 1)
            cfg[k.strip()] = v.strip().strip('"')
    return cfg


def check_project(proj_dir: Path, rep: GuardReport, forbid_brands: list[str]):
    label = proj_dir.name
    if not proj_dir.is_dir():
        rep.fail(f"[{label}] Project directory not found: {proj_dir}")
        return

    # 1. Partition table
    check_partitions(proj_dir / "partitions.csv", rep, label=label)

    # 2. sdkconfig.defaults redlines
    sdk_def = proj_dir / "sdkconfig.defaults"
    if not sdk_def.is_file():
        rep.fail(f"[{label}] Missing sdkconfig.defaults")
    else:
        cfg = parse_sdkconfig(sdk_def)
        if cfg.get("CONFIG_IDF_TARGET") != "esp32s3":
            rep.fail(f"[{label}] CONFIG_IDF_TARGET must be esp32s3")
        if cfg.get("CONFIG_SPIRAM") != "y" or cfg.get("CONFIG_SPIRAM_MODE_OCT") != "y":
            rep.fail(f"[{label}] Octal PSRAM (CONFIG_SPIRAM=y, CONFIG_SPIRAM_MODE_OCT=y) required for Badge-5 N16R8")

        always_int = cfg.get("CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL")
        if always_int is None:
            rep.warn(f"[{label}] CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL not set (recommended 512)")
        elif int(always_int) > 1024:
            rep.fail(f"[{label}] CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL={always_int} too large (> 1024 starves internal SRAM)")

        if cfg.get("CONFIG_LV_USE_BUILTIN_MALLOC") == "y":
            rep.fail(f"[{label}] FORBIDDEN: CONFIG_LV_USE_BUILTIN_MALLOC=y eats internal SRAM; use CONFIG_LV_USE_CLIB_MALLOC=y")

        if cfg.get("CONFIG_FATFS_LFN_HEAP") != "y":
            rep.warn(f"[{label}] CONFIG_FATFS_LFN_HEAP=y recommended for /OS/ long filenames")
        if cfg.get("CONFIG_FATFS_ALLOC_PREFER_EXTRAM") == "y":
            rep.fail(f"[{label}] FORBIDDEN: CONFIG_FATFS_ALLOC_PREFER_EXTRAM=y breaks SDMMC multi-sector DMA")

        # Wi-Fi streaming window invariant: TCP_WND <= RX_BA_WIN * 1440
        if "CONFIG_LWIP_TCP_WND_DEFAULT" in cfg and "CONFIG_ESP_WIFI_RX_BA_WIN" in cfg:
            wnd = int(cfg["CONFIG_LWIP_TCP_WND_DEFAULT"])
            ba = int(cfg["CONFIG_ESP_WIFI_RX_BA_WIN"])
            if wnd > ba * 1440:
                rep.fail(f"[{label}] Wi-Fi stall risk: TCP_WND ({wnd}) > RX_BA_WIN ({ba}) * 1440 ({ba*1440})")
            else:
                rep.ok(f"[{label}] Wi-Fi TCP_WND ({wnd}) <= RX_BA_WIN*1440 ({ba*1440}) OK")

        if cfg.get("CONFIG_BT_NIMBLE_ENABLED") == "y" and cfg.get("CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL") != "y":
            rep.warn(f"[{label}] Recommend CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y to keep NimBLE in PSRAM")

        rep.ok(f"[{label}] sdkconfig.defaults core redlines checked")

    # 3. Source-code redlines (main/ and components/bsp/)
    src_files = []
    for sub in ("main", "components/bsp"):
        d = proj_dir / sub
        if d.is_dir():
            for ext in ("*.c", "*.cc", "*.cpp", "*.h", "*.hpp"):
                for f in d.rglob(ext):
                    if "font" in f.name.lower():
                        continue
                    src_files.append(f)

    usb_bug_hits = []
    pa_5v_hits = []
    brand_hits = []
    for f in src_files:
        txt = f.read_text(encoding="utf-8", errors="ignore")
        rel = str(f.relative_to(proj_dir))
        if "usb_serial_jtag_is_connected(" in txt:
            usb_bug_hits.append(rel)
        if re.search(r"pa_voltage\s*=\s*5(?:\.0*)?f?\b", txt):
            pa_5v_hits.append(rel)
        low = txt.lower()
        for b in forbid_brands:
            if b and b in low:
                brand_hits.append(f"{rel} ({b})")

    if usb_bug_hits:
        rep.fail(f"[{label}] FORBIDDEN usb_serial_jtag_is_connected() latches true after unplug; use SOF frame_index check in: {usb_bug_hits}")
    if pa_5v_hits:
        rep.warn(f"[{label}] AAC1014 speaker uses 3.7V VBAT (pa_voltage=3.7f); found 5.0V in: {pa_5v_hits}")
    if brand_hits:
        rep.fail(f"[{label}] Brand leak detected: {brand_hits}")
    if not usb_bug_hits and not brand_hits:
        rep.ok(f"[{label}] Source scan clean ({len(src_files)} files checked)")


def main():
    ap = argparse.ArgumentParser(description="Badge-5 Multi-OS Platform Redline Guard")
    ap.add_argument("--project", action="append", default=[], help="Firmware project directory to audit (repeatable)")
    ap.add_argument("--bin", action="append", default=[], help="Specific .bin file to validate (repeatable)")
    ap.add_argument("--forbid-brand", default="", help="Comma-separated forbidden brand strings (case-insensitive)")
    ap.add_argument("--skip-os-dir", action="store_true", help="Skip scanning sd_card_ready/OS/*.bin")
    args = ap.parse_args()

    rep = GuardReport()
    brands = [b.strip().lower() for b in args.forbid_brand.split(",") if b.strip()]

    if args.bin:
        for bp in args.bin:
            check_os_bin(Path(bp), rep)
    else:
        check_partitions(ROOT / "partitions.csv", rep, label="pocket-multiboot")
        check_launcher_name_and_font_sync(rep)
        if not args.skip_os_dir:
            os_dir = ROOT / "sd_card_ready" / "OS"
            if os_dir.is_dir():
                bins = sorted(os_dir.glob("*.bin"))
                for b in bins:
                    check_os_bin(b, rep)
        for p in args.project:
            check_project(Path(p).resolve(), rep, brands)

    print("=" * 64)
    print("Badge-5 LCD v2 Platform Guard Report")
    print("=" * 64)
    for m in rep.passed:
        print(f"  [PASS] {m}")
    for m in rep.warnings:
        print(f"  [WARN] {m}")
    for m in rep.errors:
        print(f"  [FAIL] {m}")
    print("-" * 64)
    print(f"Summary: {len(rep.passed)} passed, {len(rep.warnings)} warnings, {len(rep.errors)} errors")
    sys.exit(1 if rep.errors else 0)


if __name__ == "__main__":
    main()
