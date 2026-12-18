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
3.5 **六轴 IMU（QMI8658A，可选体感/摇一摇/计步）**：挂在独立 **`I2C_NUM_1`**（`SCL=41, SDA=44`，7 位地址 `0x6A`，`WHO_AM_I=0x05`，`INT1=GPIO 2`），勿与音频 `I2C0 (5/15)` 混用。
3.6 **震动马达（触觉反馈 / 游戏震动 / 闹钟提醒）**：`GPIO 4`（N-MOSFET 驱动，**高电平有效**，支持直接高低电平或 LEDC PWM 调强弱，如 20~40 ms 短促按键触感；开机与休眠前必须拉低 `GPIO 4 = 0`）。
4. **电池电量与手机式充电效果（强制，防乱跳与防拔线误判规范）**：直接复用或参照 [main/battery.c](../main/battery.c) 初始化 `GPIO 7`（`ADC1_CHANNEL_6`，12-bit，12 dB 衰减，Curve-Fitting 校准，1:1 分压 `Vbat = Vadc × 2`）与 `GPIO 42`（TP4056 `STDBY` 充满脚，低电平表示充满 = `100%`；本板未接 `VDDUSB` 与 `CHRG` 脚）。**采样与防抖**：必须跨时间分散采样 ≥ 32 点（每点间隔 200 µs）去首尾 25% 极值 + EMA 低通滤波 + 带载锂电曲线（3.35V~4.12V）+ 放电单调防反弹，严禁瞬时电压直出百分比。**插拔与充电检测**：检测电脑 USB 必须比对 `USB_SERIAL_JTAG.fram_num.sof_frame_index` 在采样窗口前后是否递增（**禁用**拔线会锁死 `true` 的 `usb_serial_jtag_is_connected()`），拔线瞬间重置电压低点；充电态 = `GPIO 42 == 0` || `USB SOF 递增` || `电压抬升 ≥ 60 mV`（适配纯手机充电头），**严禁**用 `>= 4.14 V` 等静态电压猜充电（会导致满电拔线后闪电不灭）。**充电 UI 效果**：充电中状态栏显示**闪电（⚡）+ 绿色流动填充条**（参考 [main/main.c](../main/main.c)），充满定格满格绿 `100%`，拔线 2 秒内灭闪电，电量 `≤ 20%` 切红色低电警示。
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

## 4. 免拔卡全自动 USB 推送（全程无需按键）
1. 将生成的 `.bin` 复制并重命名（如 `03_NewOS.bin`）放入 `sd_card_ready/OS/`；
2. 保持 USB 线连接，直接运行（**无需手动按 A 键**，`push_os_usb.py` 会自动写单次标记重启进魔盒启动器 → 推入 TF 卡 → 自动刷入 `ota_0` 并重启直进新系统）：
   ```powershell
   python push_os_usb.py sd_card_ready\OS\03_NewOS.bin
   # 或全自动同步全部 OS/ + GAMES/ + APPS/：
   python push_os_usb.py --sync-all
   ```
   *(若卡尚未格式化，可追加 `--format` 参数。)*

---

## 5. 新机批量出货
只要把最终定版的所有系统 `.bin`（如 `01_PocketOS.bin`、`02_AIPassport.bin`、`03_xxx.bin`）统一放进 `sd_card_ready/OS/`，双击 [批量烧录新机.bat](../批量烧录新机.bat) 即可连续批量烧录任意多台新机。

---

## 6. 大型游戏 / 大资源分离规范（50 MB ~ 数 GB）

芯片内置 Flash 物理上限为 16 MB（`ota_0 = 14 MB`），开发 50 MB 以上大型游戏（RPG、音游、剧情文字冒险、语音互动游戏等）必须遵循 **“轻引擎 `.bin` + TF 卡大资源包”** 架构：

1. **目录约定（严禁改动 `/sdcard/OS/`）**：
   ```text
   /sdcard/GAMES/<game_id>/
     ├── manifest.json   # 游戏名称、版本、资源完整性校验
     ├── sprites/        # 贴图/动画（推荐 RGB565 或 RLE/QOI；大量小图打成 .pak 单包）
     ├── maps/           # 关卡/地图/剧情脚本
     ├── audio/          # BGM/配音/音效（流式 PCM/WAV/ADPCM/MP3）
     ├── fonts/          # 外置大字库
     └── saves/          # 游戏存档
   ```
2. **8 MB PSRAM 内存预算（安全上限 ≤ 6.5 MB）**：
   - 帧缓冲（240×320 RGB565 ≈ 150 KB，双缓冲 300 KB）放 PSRAM，刷屏仍走内部 RAM DMA 条带中转；
   - 当前关卡/场景贴图与精灵缓存放 PSRAM（`MALLOC_CAP_SPIRAM`，≤ 4 MB），**切换场景前必须先 `free()` 上一场景资源**；
   - 音频 BGM/语音用 `16~32 KB` 环形缓冲从 TF 卡**边读边播**，严禁把整首音频或整个 50 MB 资源一次性读入内存。
3. **TF 卡读写与防卡顿（1-bit SDMMC 20 MHz）**：
   - 顺序大块读取（`16~32 KB/次`），避免在主渲染帧里频繁 `fopen/fclose`；
   - 启动时校验 `/sdcard/GAMES/<game_id>/manifest.json`，若未插卡或缺少资源包，必须展示清晰中文引导页，严禁黑屏或死机。
4. **全自动交付与免拔卡同步**：
   - 固件引擎：`sd_card_ready/OS/xx_<GameName>.bin`（建议 ≤ 4 MB，切换系统仅需数秒）；
   - 游戏资源包：`sd_card_ready/GAMES/<game_id>/`（路径不含空格）；
   - **一键全自动同步**：进入魔盒启动器后，直接运行 `python push_os_usb.py --sync-all`（自动识别串口，自动递归创建 TF 卡子目录并增量同步 `OS/`、`GAMES/`、`APPS/`，已存在且大小一致的文件自动秒跳过；批量烧录新机也会自动同步）。
