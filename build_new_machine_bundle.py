"""
Build the verified Badge-5 LCD v2 (ESP32-S3 N16R8) new-machine flashing package (v3).
Packages:
  - FlashTool_0x0/Badge5_PassportOS_Merged_0x0.bin  (single 0x0 merged flash image)
  - prebuilt/{bootloader,partition-table,ota_data_initial,01_PassportOS,pocket_multiboot}.bin
  - sd_card_ready/OS/01_PassportOS.bin
  - flash_new_machine.py, push_os_usb.py, 一键烧录新机.bat, 新机烧录说明.txt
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
OUT_NAME = "Badge5_新机一键烧录包_PassportOS_v4.zip"

FLASH_NEW_MACHINE_PY = r'''"""
Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键批量烧录工具 (v3)
一次性写入：Bootloader(0x0, 仅B键进启动器) + 14MB分区表(0x8000) + 清理NVS/标志位
           + otadata(0xf000) + Passport OS(0x20000) + 魔盒启动器 v3(0xe70000)
若机内已插 TF 卡（哪怕是全新未格式化 / exFAT 64G~256G 卡），启动器会 2~5 秒自动转 FAT32，
并自动写入 SD:/OS/01_PassportOS.bin！
"""
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
PREBUILT = ROOT / "prebuilt"
OS_FILE = ROOT / "sd_card_ready" / "OS" / "01_PassportOS.bin"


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


def flash_one(port: str, sync_sd: bool) -> bool:
    print(f"\n>>> [1/2] 清理旧 NVS 与标志位 ({port}) ...", flush=True)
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

    print(f">>> [2/2] 烧录主板固件 ({port}) ...", flush=True)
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

    print("[成功] 主板 Flash（魔盒启动器 v3 + Passport OS）已全部烧录完成！", flush=True)
    if sync_sd and OS_FILE.exists():
        print(">>> 正在同步 01_PassportOS.bin 到机内 TF 卡（若是全新 exFAT 卡会自动 2~5 秒转 FAT32）...", flush=True)
        time.sleep(2.2)
        r2 = subprocess.run([
            sys.executable, "-u", str(ROOT / "push_os_usb.py"),
            "--port", port, "--force", "--no-boot", str(OS_FILE)
        ])
        if r2.returncode == 0:
            subprocess.run([
                sys.executable, "-m", "esptool",
                "--chip", "esp32s3", "-p", port, "-b", "460800",
                "--before", "default_reset", "--after", "hard_reset", "chip_id"
            ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            print("[成功] TF 卡已就绪并重启直接进入 AI护照多宝箱 (Passport OS)！", flush=True)
        else:
            print("[提示] 未检测到机内 TF 卡或同步跳过；机器已可直接开机运行 Passport OS。", flush=True)
            print("      后续插入任意全新/exFAT TF 卡，开机按住 B 键进启动器会自动 2~5 秒转 FAT32 并备份当前系统。", flush=True)
    return True


def main():
    ensure_deps()
    print("=" * 60)
    print("  Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键烧录工具 v4")
    print("  内置：魔盒启动器 v4（16KB防崩栈 + 极速DMA转FAT32 + 读卡容错）+ Passport OS")
    print("=" * 60)
    ans = input("新机里是否已插好 TF 卡并需要同时写入 01_PassportOS.bin？(Y/n，默认 Y): ").strip().lower()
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
            print(f"\n=== 第 {done} 台新机烧录完成！可拔线换下一台（直接回车继续，输入 q 退出）===")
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

README_TEXT = """Badge-5 LCD v2 (ESP32-S3 N16R8) 新机一键烧录包 (v3)
====================================================
v3 重点修复与升级：
1. 修复 v2 启动器切换其他系统时栈溢出重启导致进不了新系统的问题（主任务栈升至 16KB + IDLE 2KB）；
2. 重写全新/exFAT TF 卡极速 DMA FAT32 格式化引擎：64G/128G 卡由 4 分钟缩短至 2~5 秒，带实时进度条不卡死；
3. 固件 NVS 存档按去编号核心名隔离（切换/删除/重排编号均保留各系统 Wi-Fi 与个人资料）；
4. 启动器中文系统显示名（AI护照多宝箱 / 直播电视 / 工作工具箱 / 对讲机）；
5. 烧录新机时自动清理旧 NVS 与启动器标志位，旧机返刷同样干净。

内置内容：
- Bootloader (0x0)：仅按住 B 键(GPIO 48)开机或系统内长按 B 键 5 秒进启动器
- 14 MB 多系统分区表 (0x8000)
- 魔盒启动器 v3 (0xe70000)
- AI护照多宝箱 Passport OS v0.2.0-rc.74 完整规范版 (0x20000)

----------------------------------------------------
烧录方式一（推荐，支持批量连续烧录）：
1. 电脑安装 Python 3（勾选 Add Python to PATH）；
2. 解压本压缩包，双击「一键烧录新机.bat」；
3. 插上新机 USB 线，约 35 秒刷完自动重启进系统；拔线换下一台按回车继续。

烧录方式二（乐鑫官方 Flash Download Tool 工厂工具）：
- 芯片选 ESP32-S3，勾选单文件：
  FlashTool_0x0\\Badge5_PassportOS_Merged_0x0.bin
- 烧录地址：0x0
- 参数：DIO / 40MHz / 16MB，点击 START 即可！
"""


def main():
    bl = BUILD / "bootloader" / "bootloader.bin"
    pt = BUILD / "partition_table" / "partition-table.bin"
    ota = BUILD / "ota_data_initial.bin"
    app = ROOT / "sd_card_ready" / "OS" / "01_PassportOS.bin"
    launcher = BUILD / "pocket_multiboot.bin"
    push_py = ROOT / "push_os_usb.py"

    for f in [bl, pt, ota, app, launcher, push_py]:
        if not f.exists():
            raise FileNotFoundError(f"Missing required artifact: {f}")

    # Sanity verification of every binary before packaging!
    bl_bytes = bl.read_bytes()
    assert b"io48" in bl_bytes and b"io1=" not in bl_bytes, "Bootloader is NOT B-key(GPIO 48) only!"

    l_bytes = launcher.read_bytes()
    assert "AI护照".encode("utf-8") in l_bytes, "Launcher missing Chinese display names!"
    assert b"Fast FAT32 format" in l_bytes, "Launcher missing fast DMA FAT32 formatter!"

    app_hdr = app.read_bytes()[:24]
    assert app_hdr[0] == 0xE9 and struct.unpack_from("<H", app_hdr, 12)[0] == 9, "01_PassportOS.bin not valid ESP32-S3 image!"

    RELEASES.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        merged = td_path / "Badge5_PassportOS_Merged_0x0.bin"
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
            "0x20000", str(app),
            "0xe70000", str(launcher),
        ])

        # Verify merged image integrity at all offsets
        m_bytes = merged.read_bytes()
        assert m_bytes[0:4] == bl_bytes[0:4], "Merged 0x0 mismatch"
        assert m_bytes[0x8000:0x8004] == pt.read_bytes()[:4], "Merged 0x8000 mismatch"
        assert m_bytes[0x9000:0x9010] == b"\xff" * 16, "Merged NVS not clean 0xFF"
        assert m_bytes[0xf000:0xf010] == b"\xff" * 16, "Merged otadata not clean 0xFF"
        assert m_bytes[0x20000:0x20004] == app_hdr[:4], "Merged 0x20000 mismatch"
        assert m_bytes[0xe6f000:0xe6f004] == b"\xff" * 4, "Merged MBOO flag sector not clean 0xFF"
        assert m_bytes[0xe70000:0xe70004] == l_bytes[:4], "Merged 0xe70000 mismatch"

        out_zip = RELEASES / OUT_NAME
        with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            z.write(merged, "FlashTool_0x0/Badge5_PassportOS_Merged_0x0.bin")
            z.write(bl, "prebuilt/bootloader.bin")
            z.write(pt, "prebuilt/partition-table.bin")
            z.write(ota, "prebuilt/ota_data_initial.bin")
            z.write(app, "prebuilt/01_PassportOS.bin")
            z.write(launcher, "prebuilt/pocket_multiboot.bin")
            z.write(app, "sd_card_ready/OS/01_PassportOS.bin")
            z.write(push_py, "push_os_usb.py")
            z.writestr("flash_new_machine.py", FLASH_NEW_MACHINE_PY.encode("utf-8-sig"))
            z.writestr("一键烧录新机.bat", BAT_TEXT.encode("utf-8"))
            z.writestr("新机烧录说明.txt", README_TEXT.encode("utf-8-sig"))

        desktop_zip = DESKTOP / OUT_NAME
        shutil.copy2(out_zip, desktop_zip)
        print(f"OK! Built verified v3 bundle:")
        print(f"  {out_zip} ({out_zip.stat().st_size:,} B)")
        print(f"  {desktop_zip} ({desktop_zip.stat().st_size:,} B)")


if __name__ == "__main__":
    main()
