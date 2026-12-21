# AI 智能体通用开发提示词（Badge-5 LCD v2 / 魔盒多系统平台）

以后在任意电脑、任意 AI 编程智能体（Antigravity / Codex / Claude Code / Cursor 等）里移植开源固件或开发新玩法时，按场景整段复制发给智能体即可。

## 场景一：移植开源固件（GitHub / Gitee）

```text
请先克隆或拉取我的多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3-。
先阅读仓库根目录的 AGENTS.md，再按需查阅 docs/hardware-spec.md、docs/os-porting-guide.md 与 reference/WiFi-Portal-Kit/接入说明.md，自行定位并准备 ESP-IDF 5.5、Xtensa ESP32-S3 工具链与 Python（esptool/pyserial）环境。

现在我要把下面这个开源项目移植并添加到我的 Badge-5 LCD v2（ESP32-S3 N16R8，16MB Flash + 8MB PSRAM）设备上：
【这里粘贴你要移植的 GitHub / Gitee 链接】

请严格按以下规范完成移植：
1. 硬件与交互框死：按 docs/hardware-spec.md 适配 240x320 ST7789、ES8311、QMI8658A、震动马达与 TF 卡；按键与旋钮方向框死——A 键单击向上翻，B 键单击向下翻，旋钮顺时针向下翻/音量减小、逆时针向上翻/音量增加；
2. 电量与充电（强制）：按 GPIO 7 / GPIO 42 + USB SOF 实现，使用实测校准系数 1016/1000 与全段曲线（3.28V=0% ~ 4.16V=100%）+ 放电防回弹 + RTC 软重启继承，充电时显示手机式闪电与动态绿条，拔线即消；
3. 联网配网（凡需联网强制）：按 reference/WiFi-Portal-Kit/ 双二维码自动切换配网规范实现（先扫热点码，连上自动切 192.168.4.1 配网页码）；
4. TF魔盒应用（强制）：内置名为「TF魔盒应用」的页面（浏览容量及 /OS、/GAMES、/APPS，退出自动卸载）；在 /OS/ 点选 .bin 确认后写 /sdcard/OS/.auto_boot + Flash 0x00E6F000="MBOO" 重启直切该固件（启动器会自动保留各系统独立 NVS/Wi-Fi 存档）；大资源放 /GAMES/<id>/ 流式加载；
5. 超长待机与快捷回启动器（强制）：
   - 仅长按 A 键（1.5~2 秒）主动进入零射频低功耗休眠（关闭全部 Wi-Fi/BLE/外设，A/B/OK 任意键无重启瞬时唤醒回原页面），平时保持正常状态、不自动进入超长待机；
   - 长按 B 键（GPIO 48）超过 5 秒，屏幕提示 1 秒「正在返回魔盒启动器...」，向 Flash 0x00E6F000 写入 4 字节 "MBOO" 后调用 esp_restart() 直接自动重启进入魔盒启动器；
6. S3 任务栈防崩：双核 Xtensa ESP32-S3 空闲任务栈 ≥ 2048 B，常规任务 ≥ 4096 B，调度/LVGL 任务 ≥ 8192~12288 B。

严禁覆盖设备 Bootloader（0x0）、分区表（0x8000）与魔盒启动器（0xe70000）。编译验证通过后（esp32s3，≤ 14 MB），将固件保存为 sd_card_ready/OS/xx_<名称>.bin，汇报编译结果、固件大小与未验证项；经我确认后，用 push_os_usb.py 免按键自动推送到 TF 卡并重启直接进入新固件，再抓串口开机日志确认无崩溃。
```

## 场景二：从零开发新玩法 / 小游戏 / 实用应用

```text
请先克隆或拉取我的多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3-。基于这个项目，先询问我要开发什么新玩法/新固件。
先阅读仓库根目录的 AGENTS.md，再按需查阅 docs/hardware-spec.md、docs/os-porting-guide.md 与 reference/WiFi-Portal-Kit/接入说明.md，自行准备 ESP-IDF 5.5、Xtensa ESP32-S3 工具链与 Python（esptool/pyserial）环境。
保留已有修改，新建分支或独立目录开发。复用 Badge-5 LCD v2 硬件规范，重新设计界面（不照搬 demo，检查中文字体覆盖），并强制内置：
1. 实测校准电量（1016/1000，3.28V~4.16V 曲线 + 防回弹 + RTC 软重启继承 + 手机式充电闪电动效）；
2. 凡需联网用双二维码自动切换配网（reference/WiFi-Portal-Kit/）；
3. 内置「TF魔盒应用」页（支持 /OS/*.bin 点选写 .auto_boot + "MBOO" 直切启动，大游戏走轻引擎 .bin + TF 卡 /GAMES/<id>/ 流式资源）；
4. 交互与待机框死：A 键单击向上翻/长按 1.5~2 秒零射频超长待机（任意键无重启瞬时唤醒）；B 键单击向下翻/长按 5 秒提示 1 秒后写 "MBOO" 自动重启进魔盒启动器；旋钮顺时针向下翻/音量减小、逆时针向上翻/音量增加；
5. ESP32-S3 双核任务栈留足余量（空闲栈 ≥ 2048 B，常规任务 ≥ 4096 B）。
关键需求不明确时先询问，其余自主完成。严禁覆盖 0x0 / 0x8000 / 0xe70000，仅交付 esp32s3 单应用固件（≤ 14 MB，放入 sd_card_ready/OS/xx_<名称>.bin），汇报测试结果与未验证项，经我确认后用 push_os_usb.py 免按键自动推送并重启直进新固件。
```
