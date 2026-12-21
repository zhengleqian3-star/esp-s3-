"""
Build the complete ALL-IN-ONE 4-OS new-machine flashing package for Badge-5 LCD v2 (ESP32-S3 N16R8).
Contains:
  - FlashTool_0x0/Badge5_PassportOS_Merged_0x0.bin  (single 0x0 merged flash image)
  - prebuilt/{bootloader,partition-table,ota_data_initial,01_PassportOS,pocket_multiboot}.bin
  - sd_card_ready/OS/{01_PassportOS,02_BadgeTV,03_PassportAIO,04_BuddyRadar}.bin
  - sd_card_ready/APPS/Buddy/call.pcm
  - flash_new_machine.py (flashes 16MB Flash + syncs all 4 OSes to TF card hands-free, even on brand-new exFAT 64~256GB cards!)
  - push_os_usb.py, 一键烧录新机.bat, 新机烧录说明.txt
"""
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
RELEASES = ROOT / "releases"
DESKTOP = Path.home() / "Desktop"
OUT_NAME = "Badge5_新机一键烧录包_全四系统_v4.zip"

FLASH_NEW_MACHINE_PY = r'''"""
Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键烧录工具（全四系统最新完整版 v4）
1. 自动清理旧 NVS (0x9000) 与启动标志位 (0xe6f000)；
2. 一次性烧录：Bootloader(0x0, 仅B键) + 14MB分区表(0x8000) + otadata(0xf000)
               + 01 AI护照多宝箱(0x20000) + 魔盒启动器 v4(0xe70000)；
3. 若新机已插 TF 卡（哪怕是全新未格式化 / exFAT 64G~256G 卡），自动进启动器极速转 FAT32，
   并自动免拔卡写入全部 4 套最新规范固件 + 对讲机音效，完成后重启直接进入系统！
"""
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
PREBUILT = ROOT / "prebuilt"
SD_READY = ROOT / "sd_card_ready"

SYNC_ITEMS = [
    ("OS/01_PassportOS.bin",  SD_READY / "OS" / "01_PassportOS.bin"),
    ("OS/02_BadgeTV.bin",     SD_READY / "OS" / "02_BadgeTV.bin"),
    ("OS/03_PassportAIO.bin", SD_READY / "OS" / "03_PassportAIO.bin"),
    ("OS/04_BuddyRadar.bin",  SD_READY / "OS" / "04_BuddyRadar.bin"),
    ("APPS/Buddy/call.pcm",   SD_READY / "APPS" / "Buddy" / "call.pcm"),
]


def ensure_deps():
    missing = []
    for mod, pkg in [("esptool", "esptool"), ("serial", "pyserial")]:
        try:
            __import__(mod)
        except ImportError:
            missing.append(pkg)
    if missing:
        print(f"正在自动安装依赖: {', '.join(missing)} ...", flush=True)
        subprocess.check_call([sys.executable, "-m", "pip", "install", *missing])


def find_esp32s3_port() -> str:
    import serial.tools.list_ports
    for p in serial.tools.list_ports.comports():
        hwid = (p.hwid or "").upper()
        if "303A:1001" in hwid or "VID:PID=303A" in hwid:
            return p.device
    return ""


def sync_all_to_tf(port: str) -> bool:
    import serial
    sys.path.insert(0, str(ROOT))
    import push_os_usb as pu

    print("\n>>> [3/3] 正在免按键进入魔盒启动器，准备写入全部 4 套系统到机内 TF 卡...", flush=True)
    print("    （若机内是全新 64G~256G exFAT 卡，启动器会自动 4~18 秒转 FAT32，请稍候）", flush=True)

    mboo = os.path.join(tempfile.gettempdir(), "mboo_new_machine.bin")
    with open(mboo, "wb") as f:
        f.write(b"MBOO")
    r = subprocess.run([
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3", "-p", port, "-b", "460800",
        "--before", "default_reset", "--after", "hard_reset",
        "write_flash", "0xe6f000", mboo,
    ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        print("[提示] 写入启动器标志失败，跳过 TF 卡同步。", flush=True)
        return False

    time.sleep(2.5)
    ser = None
    for _ in range(18):
        try:
            s = serial.Serial()
            s.port = port
            s.baudrate = 115200
            s.timeout = 0.25
            s.write_timeout = 5.0
            s.dtr = False
            s.rts = False
            s.open()
            ser = s
            break
        except Exception:
            time.sleep(0.5)
    if ser is None:
        print(f"[提示] 无法打开串口 {port}，跳过 TF 卡同步。", flush=True)
        return False

    try:
        # Wait up to ~40s in case Launcher is formatting a brand-new 256GB card + auto-backing up
        if not pu.ping(ser, retries=75):
            print("[提示] 等待魔盒启动器握手超时（可能未插 TF 卡或正在格式化大卡）。", flush=True)
            return False

        # Clean any auto-backup duplicate (e.g. 01_passport-os.bin) if Launcher just formatted a fresh card
        ser.reset_input_buffer()
        ser.write(b"MB_LIST OS\n")
        ser.flush()
        existing = []
        t_list = time.time() + 4.0
        while time.time() < t_list:
            ln = pu.read_line(ser, timeout=1.0)
            if not ln or ln == "END":
                break
            if ln.startswith("FILE "):
                parts = ln.split()
                if len(parts) >= 2:
                    existing.append(parts[1])
        expected_names = {"01_PassportOS.bin", "02_BadgeTV.bin", "03_PassportAIO.bin", "04_BuddyRadar.bin"}
        for old_name in existing:
            if old_name.lower().endswith(".bin") and old_name not in expected_names:
                ser.reset_input_buffer()
                ser.write(f"MB_DEL OS/{old_name}\n".encode("utf-8"))
                ser.flush()
                pu.read_line(ser, timeout=2.0)
        time.sleep(0.4)

        for rel, local_path in SYNC_ITEMS:
            if not local_path.exists():
                continue
            sz = local_path.stat().st_size
            pu.stream_file(ser, local_path, f"MB_PUT_PATH {rel} {sz}", rel)

        print("\n>>> 全部 4 套系统已同步到 TF 卡，正在重启直接进入 01 AI护照多宝箱...", flush=True)
    finally:
        try:
            ser.close()
        except Exception:
            pass

    subprocess.run([
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3", "-p", port, "-b", "460800",
        "--before", "default_reset", "--after", "hard_reset", "chip_id",
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return True


def flash_one(port: str, sync_sd: bool) -> bool:
    print(f"\n>>> [1/3] 清理旧 NVS 与启动标志 ({port}) ...", flush=True)
    r_erase = subprocess.run([
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3", "-p", port, "-b", "460800",
        "--before", "default_reset", "--after", "no_reset",
        "erase_region", "0x9000", "0x6000",
    ])
    if r_erase.returncode != 0:
        print("[失败] 连接芯片出错，请检查数据线或重插 USB！", flush=True)
        return False

    subprocess.run([
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3", "-p", port, "-b", "460800",
        "--before", "no_reset", "--after", "no_reset",
        "erase_region", "0xe6f000", "0x1000",
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    print(f">>> [2/3] 烧录主板固件（魔盒启动器 v3 + AI护照多宝箱）({port}) ...", flush=True)
    cmd = [
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3",
        "-p", port,
        "-b", "460800",
        "--before", "no_reset",
        "--after", "hard_reset",
        "write_flash",
        "--flash_mode", "dio",
        "--flash_freq", "40m",
        "--flash_size", "16MB",
        "0x0",      str(PREBUILT / "bootloader.bin"),
        "0x8000",   str(PREBUILT / "partition-table.bin"),
        "0xf000",   str(PREBUILT / "ota_data_initial.bin"),
        "0x20000",  str(PREBUILT / "01_PassportOS.bin"),
        "0xe70000", str(PREBUILT / "pocket_multiboot.bin"),
    ]
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print("[失败] Flash 烧录出错，请检查数据线或重插 USB！", flush=True)
        return False

    print("[成功] 主板 Flash 已全部烧录完成！", flush=True)
    if sync_sd:
        if sync_all_to_tf(port):
            print("[成功] 新机主板 + TF卡全部 4 套系统已全部就绪！", flush=True)
        else:
            print("[提示] TF 卡未同步（若没插卡可忽略，主板已可直接运行 AI护照多宝箱）；", flush=True)
            print("      也可以用读卡器把 sd_card_ready 里的 OS 和 APPS 文件夹直接拷进 FAT32 TF 卡根目录。", flush=True)
    return True


def main():
    ensure_deps()
    print("=" * 62)
    print("  Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键换机烧录包 (全四系统 v4)")
    print("  1. AI护照多宝箱  2. 直播电视  3. 工作工具箱  4. 对讲机")
    print("=" * 62)
    ans = input("新机里是否已插好 TF 卡并自动同步全部 4 套系统？(Y/n，默认 Y): ").strip().lower()
    sync_sd = (ans != "n")

    done = 0
    while True:
        print(f"\n请插上第 {done + 1} 台新机的 USB 数据线（等待识别 ESP32-S3）...", flush=True)
        port = ""
        while not port:
            port = find_esp32s3_port()
            if not port:
                time.sleep(0.5)
        print(f"已识别设备串口: {port}", flush=True)
        if flash_one(port, sync_sd):
            done += 1
            print(f"\n=== 第 {done} 台新机烧录完成！可拔线换下一台（回车继续，输入 q 退出）===")
        else:
            print("\n按回车重试，或输入 q 退出...")
        cmd = input().strip().lower()
        if cmd == "q":
            break


if __name__ == "__main__":
    main()
'''

BAT_TEXT = """@echo off
chcp 65001 >nul 2>&1
cd /d "%~dp0"
set PY=
for %%P in (python.exe python3.exe py.exe) do (
    where %%P >nul 2>&1 && (
        set PY=%%P
        goto :found
    )
)
echo [ERROR] Python 3 not found. Please install Python 3 from https://www.python.org/downloads/ (check "Add Python to PATH").
pause
exit /b 1
:found
if /i "%PY%"=="py.exe" (
    py -3 "%~dp0flash_new_machine.py"
) else (
    %PY% "%~dp0flash_new_machine.py"
)
pause
"""

README_TEXT = """Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键烧录包（全四系统最新完整版 v4）
========================================================================
本包已集齐最新全套固件与魔盒启动器 v4，换到任意一台全新机器上刷完即刻拥有全部 4 套系统：

【v4 重点加固】
- 修复 push_os_usb 串口打开未禁 DTR/RTS 导致误触发复位退回旧系统的 Bug；
- 启动器开启 UTF-8 长文件名 + 去编号核心名容错匹配 + 20MHz→10MHz 自动降频重试读卡，根治「无法读取固件文件」；
- 启动器新增 ESP32-S3 单应用头校验（0xABCD5432），防止把 0x0 合并包误放 /OS/ 刷成重启循环。

【重要防坑提醒（给他人刷机必看）】
1. 务必使用本 v4 压缩包，请勿再发旧的 v1/v2 压缩包（旧包启动器主栈仅 3.5KB，切新固件会崩回旧系统）；
2. 以后往 TF 卡 /OS/ 里新增固件时，必须放「ESP32-S3 单应用 .bin（≤14MB）」，严禁把 Merged_0x0.bin 整片合并包放进 /OS/；
3. 若用电脑工具直刷单个新应用，地址是 0x20000（不要刷到 0x10000），也不要覆盖 0x0 Bootloader！

【主板内置】
- Bootloader (0x0)：仅按住 B 键(GPIO 48)开机，或系统内长按 B 键 5 秒自动回启动器
- 14 MB 多系统分区表 (0x8000)
- 魔盒启动器 v4 (0xe70000)：16KB 防崩主栈 + 极速 DMA FAT32 格式化(64G约4s/256G约18s) + UTF-8/降频读卡容错 + 去编号 NVS 隔离
- 默认首启系统 (0x20000)：01 AI护照多宝箱 (Passport OS)

【TF 卡全四套最新规范系统（sd_card_ready/）】
1. 01_PassportOS.bin   -> AI护照多宝箱（菜单第2位进 TF魔盒应用）
2. 02_BadgeTV.bin      -> 直播电视（首页第3项进 TF魔盒应用）
3. 03_PassportAIO.bin  -> 工作工具箱（已修 8MB PSRAM 内存不足；应用菜单第1页第9格绿色 TF 卡图标直进 TF魔盒应用）
4. 04_BuddyRadar.bin   -> 对讲机（主菜单第2位进 TF魔盒应用，含 APPS/Buddy/call.pcm 音效）

【全部 4 套系统已统一包含最新硬性规范】
- 一级首屏显眼「TF魔盒应用」入口 + 换非 FAT32 新卡弹窗确认极速转 FAT32（默认取消防误格）+ 点选 /OS/*.bin 二级确认直切
- 实测万用表校准电量 (1016/1000, 3.28V~4.16V) + 手机式充电绿色动态条与闪电
- 双二维码自动切换 Wi-Fi 配网
- A 键上翻 / 长按 A 键 2 秒零射频超长待机（任意键瞬时唤醒不重启）；B 键下翻 / 长按 B 键 5 秒自动重启回魔盒启动器
- 旋钮顺时针向下翻/减音量，逆时针向上翻/加音量

------------------------------------------------------------------------
使用方式一（最省心，一键刷主板 + 免拔卡自动写入全部 4 套系统到 TF 卡）：
1. 把新机插好 TF 卡（全新未格式化或 exFAT 64G~256G 卡也行，会自动极速转 FAT32）；
2. 解压本压缩包，双击「一键烧录新机.bat」；
3. 插上新机 USB 线，全程约 2 分钟刷完主板 + 写入 4 套系统并自动重启进入系统！

使用方式二（乐鑫官方 Flash Download Tool 图形工具 + 读卡器拷卡）：
1. 芯片选 ESP32-S3，刷单文件：FlashTool_0x0\\Badge5_PassportOS_Merged_0x0.bin
   地址填 0x0，参数：DIO / 40MHz / 16MB；
2. 把 sd_card_ready 里的 OS 和 APPS 文件夹拷到 FAT32 TF 卡根目录插回新机即可。
"""


def verify_s3_bin(path: Path):
    hdr = path.read_bytes()[:24]
    assert hdr[0] == 0xE9 and struct.unpack_from("<H", hdr, 12)[0] == 9, f"{path.name} is not valid ESP32-S3 bin!"


def main():
    bl = BUILD / "bootloader" / "bootloader.bin"
    pt = BUILD / "partition_table" / "partition-table.bin"
    ota = BUILD / "ota_data_initial.bin"
    launcher = BUILD / "pocket_multiboot.bin"
    push_py = ROOT / "push_os_usb.py"

    os_bins = [
        ROOT / "sd_card_ready" / "OS" / "01_PassportOS.bin",
        ROOT / "sd_card_ready" / "OS" / "02_BadgeTV.bin",
        ROOT / "sd_card_ready" / "OS" / "03_PassportAIO.bin",
        ROOT / "sd_card_ready" / "OS" / "04_BuddyRadar.bin",
    ]
    pcm_cands = list(Path(r"C:\Users\STG-DEV022\.gemini\antigravity\scratch\buddy-radar-upgrade").rglob("call.pcm"))
    if not pcm_cands:
        raise FileNotFoundError("Missing call.pcm for BuddyRadar!")
    pcm = pcm_cands[0]

    for f in [bl, pt, ota, launcher, push_py, *os_bins, pcm]:
        if not f.exists():
            raise FileNotFoundError(f"Missing required artifact: {f}")

    bl_bytes = bl.read_bytes()
    assert b"io48" in bl_bytes and b"io1=" not in bl_bytes, "Bootloader not B-key only!"
    l_bytes = launcher.read_bytes()
    assert "AI护照".encode("utf-8") in l_bytes and b"Fast FAT32 format" in l_bytes, "Launcher not latest v3!"
    for b in os_bins:
        verify_s3_bin(b)
    # Verify all 4 OSes contain tf_fast_format FAT32 engine (MAGICBOX label) & AUTOBOOT.TXT & TF魔盒
    for b in os_bins:
        raw = b.read_bytes()
        assert b"MAGICBOX   " in raw, f"{b.name} missing tf_fast_format!"
        assert b"AUTOBOOT.TXT" in raw, f"{b.name} missing AUTOBOOT.TXT!"
        assert "TF魔盒".encode("utf-8") in raw, f"{b.name} missing TF魔盒 entry!"

    RELEASES.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as td:
        merged = Path(td) / "Badge5_PassportOS_Merged_0x0.bin"
        subprocess.check_call([
            sys.executable, "-m", "esptool",
            "--chip", "esp32s3", "merge_bin",
            "-o", str(merged),
            "--flash_mode", "dio",
            "--flash_freq", "40m",
            "--flash_size", "16MB",
            "0x0", str(bl),
            "0x8000", str(pt),
            "0xf000", str(ota),
            "0x20000", str(os_bins[0]),
            "0xe70000", str(launcher),
        ])

        m_bytes = merged.read_bytes()
        assert m_bytes[0:4] == bl_bytes[:4]
        assert m_bytes[0x9000:0x9010] == b"\xff" * 16
        assert m_bytes[0xf000:0xf010] == b"\xff" * 16
        assert m_bytes[0xe6f000:0xe6f004] == b"\xff" * 4
        assert m_bytes[0xe70000:0xe70004] == l_bytes[:4]

        out_zip = RELEASES / OUT_NAME
        with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            z.write(merged, "FlashTool_0x0/Badge5_PassportOS_Merged_0x0.bin")
            z.write(bl, "prebuilt/bootloader.bin")
            z.write(pt, "prebuilt/partition-table.bin")
            z.write(ota, "prebuilt/ota_data_initial.bin")
            z.write(os_bins[0], "prebuilt/01_PassportOS.bin")
            z.write(launcher, "prebuilt/pocket_multiboot.bin")
            for b in os_bins:
                z.write(b, f"sd_card_ready/OS/{b.name}")
            z.write(pcm, "sd_card_ready/APPS/Buddy/call.pcm")
            z.write(push_py, "push_os_usb.py")
            z.writestr("flash_new_machine.py", FLASH_NEW_MACHINE_PY.encode("utf-8-sig"))
            z.writestr("一键烧录新机.bat", BAT_TEXT.encode("utf-8"))
            z.writestr("新机烧录说明.txt", README_TEXT.encode("utf-8-sig"))

        desktop_zip = DESKTOP / OUT_NAME
        shutil.copy2(out_zip, desktop_zip)
        print(f"OK! Built verified ALL-IN-ONE 4-OS package:")
        print(f"  {out_zip} ({out_zip.stat().st_size:,} B)")
        print(f"  {desktop_zip} ({desktop_zip.stat().st_size:,} B)")
        with zipfile.ZipFile(out_zip) as z:
            for info in z.infolist():
                print(f"    {info.filename:48s} {info.file_size:10,d} B")


if __name__ == "__main__":
    main()
