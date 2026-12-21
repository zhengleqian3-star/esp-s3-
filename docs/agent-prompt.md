# AI 智能体通用开发提示词（Badge-5 LCD v2 / 魔盒多系统平台）

以后在任意电脑、任意 AI 编程智能体（Antigravity / Codex / Claude Code / Cursor 等）里移植开源固件或开发新玩法时，按场景整段复制发给智能体即可。

## 场景一：移植开源固件（GitHub / Gitee）

```text
请先克隆或拉取我的多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3-。
先阅读仓库根目录的 AGENTS.md，再按需查阅 docs/hardware-spec.md、docs/os-porting-guide.md 与 reference/WiFi-Portal-Kit/接入说明.md，自行定位并准备 ESP-IDF 5.5、Xtensa ESP32-S3 工具链与 Python（esptool/pyserial）环境。

现在我要把下面这个开源项目移植并添加到我的 Badge-5 LCD v2（ESP32-S3 N16R8，16MB Flash + 8MB PSRAM）设备上：
【这里粘贴你要移植的 GitHub / Gitee 链接】

请严格按以下最新规范完成移植：
1. 硬件与交互框死：按 docs/hardware-spec.md 适配 240x320 ST7789、ES8311、QMI8658A、震动马达与 TF 卡（SDMMC 1-bit）；按键与旋钮方向框死——A 键单击向上翻，B 键单击向下翻，旋钮顺时针向下翻/音量减小、逆时针向上翻/音量增加；
2. 电量与充电（强制）：按 GPIO 7 / GPIO 42 + USB SOF 实现，使用实测校准系数 1016/1000 与全段曲线（3.28V=0% ~ 4.16V=100%）+ 放电防回弹 + RTC 软重启继承，充电时显示手机式闪电与动态绿条，拔线即消；
3. 联网配网（凡需联网强制）：按 reference/WiFi-Portal-Kit/ 双二维码自动切换配网规范实现（先扫热点码，连上自动切 192.168.4.1 配网页码）；
4. TF魔盒应用与换新卡弹窗格式化（硬性必检）：开启 CONFIG_FATFS_LFN_HEAP=y、CONFIG_FATFS_API_ENCODING_UTF_8=y 与 CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n（统一 UTF-8 长文件名防跨系统读卡失败，严禁把 FATFS 缓冲放 PSRAM 导致 SDMMC 退化卡顿），复用 reference/tf_fast_format/ 组件（若多模块共用 /sdcard，使用 tf_shared_mount/unmount；计算 64~256GB 剩余空间时严防 32 位 size_t 溢出）；固件必须在**一级主菜单/应用列表首屏**提供显眼且可直接点进的「TF魔盒应用」入口（严禁隐藏在二级设置或仅靠秘密组合键进入！休眠或重启前须卸载 `/sdcard`）；进入「TF魔盒应用」若检测到非 FAT32 新卡（exFAT/未格式化/GPT），必须弹出二级确认框「检测到新卡(非FAT32)，是否格式化为 FAT32？」（默认高亮取消防误格，确认后走 32 KB 内部 DMA 极速格式化并带进度条、自动建 /OS /GAMES /APPS 目录并备份当前系统，老 FAT32 卡绝不触发）；在 /OS/ 点选 .bin 弹出二级确认菜单「确认进入新系统？」（确认进入 / 取消返回，支持旋钮和 A/B 选择），确认后写 /sdcard/OS/AUTOBOOT.TXT + Flash 0x00E6F000="MBOO" 重启直切该固件；Wi-Fi 与小配置存标准 NVS（启动器按去编号核心名独立备份/恢复，重编号不丢数据），严禁依赖 Flash storage/spiffs 分区，头像/名片/音频/大存档一律存 TF 卡 /sdcard/APPS/<系统名>/ 或 /sdcard/GAMES/<id>/，/OS/*.bin 文件名保持纯 ASCII 且必须是纯单应用 .bin（严禁放 0x0 合并包）；
5. 超长待机与快捷回启动器（强制）：
   - 仅长按 A 键（1.5~2 秒）主动进入零射频低功耗休眠（关闭全部 Wi-Fi/BLE/外设，A/B/OK 任意键无重启瞬时唤醒回原页面，严禁唤醒时 esp_restart()），平时保持正常状态、不自动休眠；
   - 长按 B 键（GPIO 48）超过 5 秒，屏幕提示 1 秒「正在返回魔盒启动器...」，向 Flash 0x00E6F000 写入 4 字节 "MBOO" 后调用 esp_restart() 直接自动重启进入魔盒启动器；
6. S3 任务栈与 8MB PSRAM 卸载防崩：双核 Xtensa ESP32-S3 空闲任务栈 ≥ 2048 B，主任务 ≥ 8192~16384 B，常规任务 ≥ 4096 B，调度/LVGL 任务 ≥ 8192~12288 B，禁止在任务栈上分配大数组；同时启用 Wi-Fi/BLE/TLS/LVGL/语音时必须开启 SPIRAM_MALLOC_ALWAYSINTERNAL=2048、SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y、MBEDTLS_EXTERNAL_MEM_ALLOC=y、BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y，并将非 DMA 的 LVGL/音频缓冲放到 PSRAM，杜绝内部 SRAM 碎片化导致「内存不足」。

严禁覆盖设备 Bootloader（0x0）、分区表（0x8000）与魔盒启动器（0xe70000）。编译验证通过后（esp32s3，≤ 14 MB），将固件保存为 sd_card_ready/OS/xx_<名称>.bin，汇报编译结果、固件大小与未验证项；经我确认后，用 push_os_usb.py 免按键自动推送到 TF 卡并重启直接进入新固件，再抓串口开机日志确认无崩溃。
```

## 场景二：从零开发新玩法 / 小游戏 / 实用应用

```text
请先克隆或拉取我的多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3-。基于这个项目，先询问我要开发什么新玩法/新固件。
先阅读仓库根目录的 AGENTS.md，再按需查阅 docs/hardware-spec.md、docs/os-porting-guide.md 与 reference/WiFi-Portal-Kit/接入说明.md，自行准备 ESP-IDF 5.5、Xtensa ESP32-S3 工具链与 Python（esptool/pyserial）环境。
保留已有修改，新建分支或独立目录开发。复用 Badge-5 LCD v2 硬件规范，重新设计界面（不照搬 demo，检查中文字体覆盖），并强制内置：
1. 实测校准电量（1016/1000，3.28V~4.16V 曲线 + 防回弹 + RTC 软重启继承 + 手机式充电闪电动效）；
2. 凡需联网用双二维码自动切换配网（reference/WiFi-Portal-Kit/）；
3. 「TF魔盒应用」一级首屏入口与换新卡弹窗格式化（硬性必检）：开启 CONFIG_FATFS_LFN_HEAP=y、CONFIG_FATFS_API_ENCODING_UTF_8=y 与 CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n，复用 reference/tf_fast_format/（多模块共用 `/sdcard` 时走 `tf_shared_mount/unmount`，64~256GB 空间计算用 64 位防溢出）；必须在**一级主菜单/应用列表首屏**放显眼的「TF魔盒应用」入口（严禁隐藏在二级设置或秘密组合键里！）；在「TF魔盒应用」检测到非 FAT32 新卡时必须弹窗确认（默认高亮取消防误格），确认后走 32 KB 内部 DMA 极速转 FAT32 并带进度条、自动建目录及备份当前系统，老卡绝不误格；/OS/*.bin 保持纯 ASCII 文件名且必须是纯单应用 .bin（严禁放 0x0 合并包），点选弹二级确认菜单写 AUTOBOOT.TXT + "MBOO" 直切启动；Wi-Fi/小配置存 NVS 按去编号核心名自动独立备份，严禁依赖 Flash storage/spiffs 分区，头像/图片/大资源统一存 TF 卡 /sdcard/APPS/<系统名>/ 或 /sdcard/GAMES/<id>/；
4. 交互与待机框死：A 键单击向上翻 / 长按 1.5~2 秒零射频超长待机（任意键无重启瞬时唤醒回原页，平时不自动休眠）；B 键单击向下翻 / 长按 5 秒提示 1 秒写 "MBOO" 自动重启进魔盒启动器；旋钮顺时针向下翻/音量减小、逆时针向上翻/音量增加；
5. ESP32-S3 双核任务栈与 8MB PSRAM 卸载：空闲栈 ≥ 2048 B，常规任务 ≥ 4096 B，禁止栈上开大数组；Wi-Fi/LWIP/TLS/BLE/非 DMA LVGL 与音频缓冲一律开启 PSRAM 卸载（ALWAYSINTERNAL=2048），避免内部 SRAM 碎片化报「内存不足」。
关键需求不明确时先询问，其余自主完成。严禁覆盖 0x0 / 0x8000 / 0xe70000，仅交付 esp32s3 单应用固件（≤ 14 MB，放入 sd_card_ready/OS/xx_<名称>.bin），汇报测试结果与未验证项，经我确认后用 push_os_usb.py 免按键自动推送并重启直进新固件。
```
