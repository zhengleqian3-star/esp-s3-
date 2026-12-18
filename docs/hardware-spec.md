# Badge-5 LCD v2 硬件规格与分区契约

本文记录 COM12（**Badge-5 LCD v2**）经固件反查与真机实测验证的权威硬件规格，供所有新系统移植与多系统启动器维护查阅。

---

## 一、整机硬件概览

| 项目 | 规格 |
| --- | --- |
| 主控芯片 | ESP32-S3 N16R8（Xtensa LX7 双核，无安全启动/无加密） |
| Flash | 16 MB，DIO 模式，40 MHz |
| PSRAM | 8 MB Octal（八线，80 MHz） |
| 显示屏 | ST7789 240 × 320 彩色 TFT（RGB565，SPI2，颜色反转） |
| 无线 | 2.4 GHz Wi-Fi 802.11 b/g/n；Bluetooth 5 LE（NimBLE） |
| 音频 | ES8311 编解码芯片（内置麦克风 + 扬声器，独立功放使能） |
| 交互输入 | 正交旋转编码器（含按压确认）+ A 键 + B 键 |
| 电源 | 硬件自锁电源开关（物理通断供电，非软件按键） |
| 扩展存储 | TF 卡槽（1-bit SDMMC，仅支持 FAT32） |
| 调试/传输口 | USB Type-C（ESP32-S3 原生 USB Serial/JTAG，VID:PID `303A:1001`） |

---

## 二、权威 GPIO 引脚分配表

### 1. ST7789 240×320 显示屏（`SPI2_HOST`）
| 信号 | GPIO | 说明 |
| --- | --- | --- |
| `MOSI` | `9` | SPI2 数据输出 |
| `SCLK` | `10` | SPI2 时钟（实测 10~20 MHz 稳定） |
| `CS` | `11` | 片选 |
| `DC` | `12` | 数据/命令选择 |
| `RESET` | `46` | 复位（复位后需延时 ≥ 100 ms） |
| `BACKLIGHT` | `14` | LEDC PWM 背光（20 kHz，高电平点亮） |

**必配 11 组厂商初始化寄存器**（`esp_lcd_panel_init` 后发送，再调用 `esp_lcd_panel_invert_color(panel, true)`）：
```c
{ 0xB2,  5, { 0x0C, 0x0C, 0x00, 0x33, 0x33 } },
{ 0xB7,  1, { 0x35 } },
{ 0xBB,  1, { 0x19 } },
{ 0xC0,  1, { 0x2C } },
{ 0xC2,  1, { 0x01 } },
{ 0xC3,  1, { 0x12 } },
{ 0xC4,  1, { 0x20 } },
{ 0xC6,  1, { 0x1E } },
{ 0xD0,  2, { 0xA4, 0xA1 } },
{ 0xE0, 14, { 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23 } },
{ 0xE1, 14, { 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23 } },
```

### 2. 交互输入（全部低电平有效，开启内部上拉）
| 信号 | GPIO | 说明 |
| --- | --- | --- |
| `ENC_A` | `38` | 旋钮 A 相（每物理一格 4 脉冲） |
| `ENC_B` | `40` | 旋钮 B 相 |
| `BTN_OK` | `39` | 旋钮按压确认 |
| `BTN_A` | `1` | A 键（返回；兼 **Bootloader 开机进多系统启动器触发键**） |
| `BTN_B` | `48` | B 键（主页 / 刷新 / 语音等） |

### 3. TF 卡槽（1-bit SDMMC，开启 `SDMMC_SLOT_FLAG_INTERNAL_PULLUP`）
| 信号 | GPIO | 说明 |
| --- | --- | --- |
| `SD_CLK` | `45` | 时钟（Strapping 脚，勿作开机按键） |
| `SD_CMD` | `47` | 命令线 |
| `SD_D0` | `21` | 数据线 0（1-bit 模式，20 MHz 稳定） |

### 4. ES8311 音频与外设控制
| 信号 | GPIO | 说明 |
| --- | --- | --- |
| `I2C_SDA` | `5` | I2C0 数据（ES8311 7 位地址 `0x18` / 8 位 `0x30`） |
| `I2C_SCL` | `15` | I2C0 时钟（100 kHz） |
| `I2S_MCLK` | `16` | I2S0 主时钟（MCLK = 256 × fs） |
| `I2S_BCLK` | `8` | I2S0 位时钟 |
| `I2S_WS` | `17` | I2S0 声道时钟（LRCLK） |
| `I2S_DOUT` | `6` | 扬声器音频输出 |
| `I2S_DIN` | `18` | 麦克风音频输入 |
| `PA_ENABLE` | `3` | 扬声器功放使能（高电平开启，开机默认拉低） |
| `VIBRATION` | `4` | 震动马达控制（开机默认拉低） |

### 5. 电池电量与充电状态检测（反查自官方 `pocket_terminal.bin`）
| 信号 | GPIO | 说明 |
| --- | --- | --- |
| `VBAT_ADC` | `7` | `ADC1_CHANNEL_6`（12-bit，12 dB 衰减，1:1 电阻分压，实际电压 `Vbat = Vadc × 2`） |
| `CHG_STAT` | `42` | 充电状态输入引脚（低电平表示正在充电） |

---

## 三、16 MB 多系统分区表契约（`partitions.csv`）

完全兼容原版 Pocket OS 的所有数据区，同时提供 4 MB 主系统槽与 1.6 MB 独立启动器槽：

| 分区名 | 类型/子类型 | 偏移 | 大小 | 用途 |
| --- | --- | --- | --- | --- |
| `nvs` | `data/nvs` | `0x00009000` | `24 KB` | 当前激活系统配置（切换系统时自动按系统名备份/恢复到 `SD:/OS/.nvs/`） |
| `otadata` | `data/ota` | `0x0000f000` | `8 KB` | OTA 启动槽选择（始终指向 `ota_0`） |
| `phy_init` | `data/phy` | `0x00011000` | `4 KB` | RF 校准数据 |
| `ota_0` | `app/ota_0` | `0x00020000` | **4 MB** | **当前运行系统槽**（可容纳任意 ≤ 4 MB 的 ESP32-S3 固件） |
| `ota_1` | `app/ota_1` | `0x00420000` | `2 MB` | 保留备用槽 |
| `journal` | `data/nvs` | `0x00620000` | `64 KB` | Pocket OS 原生日志（原位保留） |
| `saves` | `data/nvs` | `0x00630000` | `256 KB` | Pocket OS 原生存档（原位保留） |
| `package0~3` | `data/0x40~43` | `0x00670000` | `4 × 2 MB` | Pocket OS 内置作品槽（原位保留） |
| `launcher` | `app/test` | `0x00e70000` | `1.6 MB` | **Pocket MultiBoot 全中文多系统启动器** |
