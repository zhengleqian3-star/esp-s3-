# Pocket MultiBoot — COM12 (Badge-5 LCD v2) SD 卡多系统启动器

专为 **ESP32-S3 N16R8 + Badge-5 LCD v2（ST7789 240×320 + 旋钮 + A/B 键 + TF 卡）** 打造的 SD 卡多系统启动器。

## 核心特性
- **完全兼容原版 Pocket OS**：所有原版分区（`nvs`, `otadata`, `ota_0`, `ota_1`, `journal`, `saves`, `package0..3`）偏移与大小保持 100% 一致，仅占用原版空闲的 `reserved`（`0x00e70000`, 1.6 MB）放置启动器。
- **任意系统一键回到启动器（无需修改闭源固件）**：
  - **正常开机**：直接进入当前激活的系统（`ota_0`），无任何延迟。
  - **开机时按住 A 键（GPIO 1）1 秒**：Bootloader 自动进入 **Pocket MultiBoot SD 卡多系统选单**。
- **SD 卡存放多套系统 + NVS 独立隔离**：
  - 将多套 ESP32-S3 固件 `.bin` 放入 SD 卡根目录 `/OS/` 文件夹（如 `01_PocketOS.bin`、`02_AIPassport.bin`、`03_xxx.bin`）。
  - 切换系统时自动校验芯片类型（拒绝误刷 ESP32-C3 等非 S3 镜像），自动将当前系统的 24 KB `nvs` 备份到 `/OS/.nvs/<系统名>.nvs`，再写入新系统并恢复对应 `nvs`，重启后永久生效。
- **机内备份**：支持直接把当前 `ota_0` 里的系统备份成 `SD:/OS/backup_ota0.bin`。

## 硬件引脚（反查自 `pocket_terminal.bin`）
- **ST7789 240×320 (SPI2)**: `MOSI=9`, `SCLK=10`, `CS=11`, `DC=12`, `RST=46`, `BL=14` (20kHz LEDC), `INVERT=true`, `BGR`
- **SD 卡 (1-bit SDMMC)**: `CLK=45`, `CMD=47`, `D0=21`（内部上拉）
- **输入（低电平有效，内部上拉）**: 旋钮 `A=38, B=40`，旋钮按压确认 `OK=39`，按键 A `BACK=1`（同时为开机启动器触发键），按键 B `RELOAD=48`

## 安装与使用

### 1. 刷入多系统启动器（不擦除原 Pocket OS）
```powershell
python install_multiboot.py install --port COM12
# 如需先做 16MB 整片备份，可加上 --backup
```

### 2. 准备 SD 卡 `/OS/` 目录
将 `sd_card_ready/OS/` 文件夹复制到 FAT32 格式的 TF 卡根目录（里面已为你提取好 `01_PocketOS.bin`）。后续把其他适配 Badge-5 v2（ESP32-S3）的 `.bin` 固件也放进 `/OS/` 即可。

### 3. 切换系统操作
- 关机 → **按住 A 键** → 开机保持约 1 秒 → 进入 **POCKET MULTIBOOT** 界面。
- **旋钮**：上下选择系统
- **旋钮按压（OK）**：确认刷入并重启进入该系统
- **A 键**：取消 / 退出并启动当前系统
- **B 键**：重新扫描 SD 卡
