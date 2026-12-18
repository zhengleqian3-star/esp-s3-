"""
Batch Flasher for Badge-5 LCD v2 (ESP32-S3 N16R8, 16MB Flash).

Auto-detects any connected ESP32-S3 USB Serial/JTAG port (VID:PID 303A:1001),
flashes Pocket MultiBoot + 4MB partition table + default OS (01_PocketOS.bin)
in ~15 seconds per machine, and optionally formats & pushes all OS images to
the internal TF card over USB!
"""
import argparse
import subprocess
import sys
import time
from pathlib import Path
import serial
import serial.tools.list_ports

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
PREBUILT = ROOT / "prebuilt"


def pick_bin(build_rel: str, prebuilt_name: str) -> Path:
    b = BUILD / build_rel
    return b if b.exists() else (PREBUILT / prebuilt_name)


BOOTLOADER = pick_bin("bootloader/bootloader.bin", "bootloader.bin")
PART_TABLE = pick_bin("partition_table/partition-table.bin", "partition-table.bin")
OTA_DATA = pick_bin("ota_data_initial.bin", "ota_data_initial.bin")
LAUNCHER = pick_bin("pocket_multiboot.bin", "pocket_multiboot.bin")
OS_DIR = ROOT / "sd_card_ready" / "OS"
DEFAULT_OS = OS_DIR / "01_PocketOS.bin"


def find_esp32s3_ports():
    ports = []
    for p in serial.tools.list_ports.comports():
        hwid = (p.hwid or "").upper()
        if "303A:1001" in hwid or "303A" in hwid:
            ports.append(p.device)
    return ports


def flash_one_machine(port: str, default_os: Path, baud: int, push_sd: bool, format_sd: bool):
    cmd = [
        sys.executable, "-m", "esptool",
        "--chip", "esp32s3",
        "--port", port,
        "--baud", str(baud),
        "write_flash",
        "--flash_mode", "dio",
        "--flash_freq", "40m",
        "--flash_size", "16MB",
        "0x0", str(BOOTLOADER),
        "0x8000", str(PART_TABLE),
        "0xf000", str(OTA_DATA),
        "0x20000", str(default_os),
        "0xe70000", str(LAUNCHER),
    ]
    print(f"\n[1/2] 正在向 {port} 烧录多系统启动器 + 默认系统 ({default_os.name})...", flush=True)
    t0 = time.time()
    subprocess.check_call(cmd)
    print(f"OK! 内部 Flash 烧录完成（耗时 {time.time() - t0:.1f} 秒）！", flush=True)

    if not push_sd:
        return

    os_bins = sorted(OS_DIR.glob("*.bin"))
    if not os_bins:
        print("警告: sd_card_ready/OS 下没有找到 .bin 文件，跳过 TF 卡推送。")
        return

    print("\n[2/2] 准备通过 USB 向机内 TF 卡写入多套系统：")
    for b in os_bins:
        print(f"  - {b.name} ({b.stat().st_size / (1024*1024):.2f} MB)")
    input("请【按住设备 A 键】不放，然后按回车键继续...")

    # Trigger RTS reset while user holds A -> enters Pocket MultiBoot
    s = serial.Serial(port, 115200, timeout=0.2)
    s.setDTR(False)
    s.setRTS(True)
    time.sleep(0.1)
    s.setRTS(False)
    time.sleep(2.2)
    s.close()
    print("可以松开 A 键了！正在通过 USB 写入 TF 卡...", flush=True)

    push_cmd = [sys.executable, str(ROOT / "push_os_usb.py"), "--port", port, "--no-boot"]
    if format_sd:
        push_cmd.append("--format")
    push_cmd += [str(b) for b in os_bins]
    if (ROOT / "sd_card_ready" / "GAMES").exists() or (ROOT / "sd_card_ready" / "APPS").exists():
        push_cmd.append("--sync-games")
    subprocess.check_call(push_cmd)
    print("OK! 机内 TF 卡（系统与资源包）已全部写入完成！", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", default=None, help="指定串口（默认自动识别 ESP32-S3）")
    p.add_argument("--baud", type=int, default=460800, help="烧录波特率（默认 460800）")
    p.add_argument("--default-os", type=Path, default=DEFAULT_OS, help="默认写入 ota_0 的系统")
    p.add_argument("--with-sd", action="store_true", help="烧完后同时通过 USB 推送全部 OS 到机内 TF 卡")
    p.add_argument("--format-sd", action="store_true", help="推送 TF 卡前先机内格式化为 FAT32")
    p.add_argument("--once", action="store_true", help="只烧录一台后退出（默认循环批量烧录）")
    p.add_argument("--interactive", action="store_true", help="启动时交互选择烧录模式")
    args = p.parse_args()

    if args.interactive:
        print("==================================================")
        print("  Pocket MultiBoot 新机批量烧录 (Badge-5 LCD v2)")
        print("==================================================")
        print("  [1] 仅烧录内部 Flash（多系统启动器 + PocketOS，约15秒/台）")
        print("  [2] 烧录内部 Flash + USB 免拔卡推送全部系统到 TF 卡（不格式化）")
        print("  [3] 烧录内部 Flash + 机内格式化 FAT32 + USB 推送全部系统到 TF 卡")
        print()
        mode = input("请选择模式 (1/2/3，默认 1): ").strip()
        if mode == "2":
            args.with_sd = True
        elif mode == "3":
            args.with_sd = True
            args.format_sd = True

    for f in (BOOTLOADER, PART_TABLE, OTA_DATA, LAUNCHER, args.default_os):
        if not f.exists():
            sys.exit(f"缺少必要文件: {f}")

    print("==============================================")
    print("  Pocket MultiBoot 新机批量烧录工具 (Badge-5)")
    print("==============================================")
    print(f"默认首发系统: {args.default_os.name}")
    print(f"同时 USB 写入 TF 卡: {'是' if args.with_sd else '否（推荐批量用读卡器拷卡更快）'}")

    count = 0
    while True:
        count += 1
        print(f"\n--- 准备烧录第 {count} 台设备 ---")
        if not args.once:
            ans = input("接好新机器并打开电源后，按回车开始烧录（输入 q 退出）: ").strip().lower()
            if ans == "q":
                break

        port = args.port
        if not port:
            ports = find_esp32s3_ports()
            if not ports:
                print("未检测到 ESP32-S3 设备！请检查 USB 线和电源开关后重试。")
                if args.once:
                    sys.exit(1)
                count -= 1
                continue
            if len(ports) > 1:
                print(f"检测到多个 ESP32-S3 串口: {ports}，默认选择第一个 {ports[0]}（建议一次只插一台）。")
            port = ports[0]
            print(f"自动识别到设备串口: {port}")

        try:
            flash_one_machine(port, args.default_os, args.baud, args.with_sd, args.format_sd)
            print(f"\n>>> 第 {count} 台设备 ({port}) 烧录成功！可以拔线换下一台。")
        except Exception as e:
            print(f"\n!!! 第 {count} 台设备烧录失败: {e}")
            if args.once:
                sys.exit(1)

        if args.once:
            break


if __name__ == "__main__":
    main()
