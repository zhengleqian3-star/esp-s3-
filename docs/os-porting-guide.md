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
4. **架构清理**：移除 ESP32-C3 专用 API（如 `riscv/rvruntime-frames.h`、`esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown`、仅含 C3 二进制库的组件）。

---

## 3. 编译与体积验收
只编译 app 镜像（`idf.py app`），检查生成的 `build/<app>.bin`：
- 芯片头必须为 `ESP32-S3`；
- 文件大小必须 **≤ 4,194,304 字节（4 MB）**。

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
