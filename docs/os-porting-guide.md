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
5. **「TF魔盒应用」一级显眼入口与新卡弹窗格式化（硬性必检）**：挂载 1-bit SDMMC（`CLK=45, CMD=47, D0=21`，开启 `SDMMC_SLOT_FLAG_INTERNAL_PULLUP`，FAT32 `/sdcard`，开启 `CONFIG_FATFS_LFN_HEAP=y`），复用 [reference/tf_fast_format](../reference/tf_fast_format/include/tf_fast_format.h) 组件。必须在**一级主菜单/应用列表首屏**提供显眼且可直接点进的 **「TF魔盒应用」** 入口（严禁藏在二级设置或隐藏组合键里！）。进入时若检测到非 FAT32 新卡（`TF_MOUNT_BAD_FS`），必须弹出二级确认框（默认高亮取消防误格），确认后走 32 KB 内部 DMA 极速转 FAT32 并带实时进度条、自动建 `/OS` `/GAMES` `/APPS` 目录并备份当前系统；点选 `/sdcard/OS/*.bin` 弹「确认进入新系统？」二级菜单，确认后写 `/sdcard/OS/AUTOBOOT.TXT` + `"MBOO"` 重启直切。所有扩展数据仅允许读写 `/sdcard/APPS/<系统名>/` 或 `/sdcard/GAMES/`，**严禁改动 `/sdcard/OS/` 下的已有镜像与 `.nvs`**。
6. **主动零射频超长待机与长按 B 键回启动器（硬性必检）**：
   - **仅长按 A 键（`GPIO 1`，1.5~2 秒）主动进入零射频超长待机**：平时保持正常状态、**严禁自动休眠**；进入前彻底关闭 Wi-Fi/BLE/外设并拉低背光 `GPIO 14 = 0`、功放 `GPIO 3 = 0`、震动 `GPIO 4 = 0`、卸载 TF 卡；绑定 `GPIO 1 (A)`、`GPIO 39 (OK)`、`GPIO 48 (B)` 为 `GPIO_INTR_LOW_LEVEL` 唤醒源后进入 `esp_light_sleep_start()`，**唤醒后严禁调用 `esp_restart()`**，直接恢复外设毫秒级回到原页面。
   - **长按 B 键（`GPIO 48`，≥ 5 秒）返回魔盒启动器**：屏幕提示 1 秒「正在返回魔盒启动器...」，向 `0x00E6F000` 写入 4 字节 `"MBOO"` 后 `esp_restart()` 直接重启进魔盒启动器。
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
