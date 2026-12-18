# 新系统移植与接入 Pocket MultiBoot 指南

任何想放进设备 TF 卡 `/OS/` 目录、实现随时一键切换的第三方开源固件，均按以下 5 步适配。

---

## 1. 基础配置（`sdkconfig.defaults`）
必须与 Badge-5 LCD v2 硬件与多系统分区对齐：
```ini
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESPTOOLPY_FLASHMODE_DIO=y
CONFIG_ESPTOOLPY_FLASHFREQ_40M=y
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y

CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_SPIRAM_USE_MALLOC=y

CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_PARTITION_TABLE_OFFSET=0x8000
CONFIG_COMPILER_OPTIMIZATION_SIZE=y
CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y
```
直接复制本仓库根目录的 `partitions.csv` 到目标工程。

---

## 2. 硬件适配清单
参照 [docs/hardware-spec.md](hardware-spec.md) 替换目标工程的板级驱动：
1. **显示**：`SPI2_HOST`（`MOSI=9, SCLK=10, CS=11, DC=12, RST=46, BL=14`）+ 11 组厂商寄存器 + 内部 RAM DMA 缓冲中转。
2. **输入**：将原工程按键映射到 `ENC_A=38, ENC_B=40`（`±4` 脉冲一步）、`OK=39`、`A=1`、`B=48`。
3. **音频**：若使用 ES8311，配置 `I2C0 (SDA=5, SCL=15, 0x18)`、`I2S0 (MCLK=16, BCLK=8, WS=17, DOUT=6, DIN=18)` 与功放 `GPIO 3`。
4. **电池电量与充电检测（强制）**：参考 [main/battery.c](../main/battery.c) 初始化 `GPIO 7`（`ADC1_CHANNEL_6`，12 dB 衰减，1:1 分压 `Vbat = Vadc × 2`）与 `GPIO 42`（低电平有效 = 充电中），在状态栏实时显示电量百分比与充电标识。
5. **TF 卡扩展入口页面（强制）**：挂载 1-bit SDMMC（`CLK=45, CMD=47, D0=21`，开启 `SDMMC_SLOT_FLAG_INTERNAL_PULLUP`，FAT32 `/sdcard`），在固件主菜单提供 **「TF 卡 / 扩展空间」** 页面，用于后续扩展小游戏、实用工具与外部资源。所有扩展数据仅允许读写 `/sdcard/APPS/<系统名>/` 或 `/sdcard/GAMES/`，**严禁改动 `/sdcard/OS/`**。
6. **手机式超长待机与息屏唤醒（强制，必须有明确开通/开关方式）**：
   - **开通与触发方式**：在设置/系统页提供 **「超长待机：开 / 关」**（NVS 持久化，可选息屏时长 `30s / 1m / 3m / 常亮`），并支持快捷手动息屏（如 **长按 A 键 1.5s** 或菜单 **「立即息屏待机」**）；关闭时保持常亮不休眠。
   - 开启后：无操作 `20~30s` 自动降背光（`GPIO 14` LEDC 15%）；
   - 无操作 `45~60s`（或手动快捷息屏）关背光、发 ST7789 `0x28 (DISPOFF)` + `0x10 (SLPIN)`、拉低 `GPIO 3`（功放）、进 `esp_light_sleep_start()`，支持 `GPIO 1 / 39 / 48` 按键秒唤醒恢复原页面；
   - **超长深度待机（零联网 / 零射频 / 全按键任意唤醒）**：息屏 `10~15 min` 且未充电（`GPIO 42 == 1`）时，必须先保存状态并**彻底关闭所有联网与射频发射**（`esp_wifi_stop/deinit`、关闭 BLE/BT 控制器），关闭屏幕背光（`GPIO 14 = 0`）与 ST7789 睡眠、拉低功放 `GPIO 3 = 0` 与震动 `GPIO 4 = 0`、关闭 ES8311/I2S/ADC、卸载 TF 卡；随后通过 `gpio_wakeup_enable()` 绑定全部按键（`GPIO 1` A 键、`GPIO 39` OK 键、`GPIO 48` B 键，`GPIO_INTR_LOW_LEVEL`）+ `esp_sleep_enable_gpio_wakeup()` 进入全断网深度 `esp_light_sleep_start()`，实现**任意按键毫秒级唤醒**与超长待机（切勿对 `GPIO 39/48` 使用 Deep Sleep `EXT0/EXT1`，ESP32-S3 硬件不支持）。
7. **Wi-Fi 配网（凡联网固件统一复用）**：直接复制 [reference/WiFi-Portal-Kit/components/wifi_portal](../reference/WiFi-Portal-Kit/components/wifi_portal) 到目标工程的 `components/` 目录，按 [接入说明.md](../reference/WiFi-Portal-Kit/接入说明.md) 注册依赖并调用 `wifi_portal_connect(false, wifi_portal_draw_240x320, &screen)`，实现双二维码扫码配网与 NVS 自动重连（`wifi_portal/station_v1`）。
8. **架构清理**：移除 ESP32-C3 专用 API（如 `riscv/rvruntime-frames.h`、`esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown`、仅含 C3 二进制库的组件）。

---

## 3. 编译、烧入后直进新固件与体积验收
只编译 app 镜像（`idf.py app`），检查生成的 `build/<app>.bin`：
- 芯片头必须为 `ESP32-S3`；
- 文件大小必须 **≤ 14,680,064 字节（14 MB）**；
- **直进新固件规范**：无论是通过启动器选择切换，还是烧入/安装新固件，完成后必须自动设置启动分区为 `ota_0` 并执行 `esp_restart()`，确保机器重启后**直接进入新固件主页面**，不得停留在启动器或等待人工复位。

---

## 4. 免拔卡 USB 推送到单台设备
1. 将生成的 `.bin` 复制并重命名（如 `03_NewOS.bin`）放入 `sd_card_ready/OS/`；
2. 提示用户**按住 A 键**并重启设备进入「口袋多系统启动器」；
3. 运行：
   ```powershell
   C:\Users\STG-DEV022\.espressif\python_env\idf5.5_py3.12_env\Scripts\python.exe push_os_usb.py --port COM12 sd_card_ready\OS\03_NewOS.bin
   ```
   *(若卡尚未格式化，可追加 `--format` 参数。)*

---

## 5. 新机批量出货
只要把最终定版的所有系统 `.bin`（如 `01_PocketOS.bin`、`02_AIPassport.bin`、`03_xxx.bin`）统一放进 `sd_card_ready/OS/`，双击 [批量烧录新机.bat](../批量烧录新机.bat) 即可连续批量烧录任意多台新机。
