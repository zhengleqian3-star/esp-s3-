# AI 智能体通用开发提示词（Badge-5 LCD v2 / 魔盒多系统平台）

以后在任意电脑、任意 AI 编程智能体（Antigravity / Codex / Claude Code / Cursor 等）里开发新玩法、新应用或移植开源固件时，直接整段复制下面这段发给智能体即可：

```text
请先克隆或拉取完整项目源码：https://github.com/zhengleqian3-star/esp-s3-。基于这个项目，先询问我要开发什么新玩法/新固件。
先阅读仓库根目录的 AGENTS.md，再按需查阅 docs/hardware-spec.md、docs/os-porting-guide.md 与 reference/WiFi-Portal-Kit/接入说明.md，自行定位并准备 ESP-IDF 5.5、Xtensa ESP32-S3 工具链与 Python（esptool/pyserial）环境。
保留已有修改，新建分支或独立目录开发。严格复用 Badge-5 LCD v2（ESP32-S3 N16R8，16MB Flash + 8MB PSRAM）硬件引脚、旋钮防连跳、音频、陀螺仪 QMI8658A 与震动马达规范；重新设计应用界面，不照搬 demo；中文界面检查字体覆盖。
新固件必须满足以下产品规范：
1. 电量与充电：按 GPIO 7 / GPIO 42 + USB SOF 防乱跳规范实现，充电时显示手机式闪电与动态充电条，拔线即消；
2. 联网配网：凡涉及 Wi-Fi，按 reference/WiFi-Portal-Kit/ 双二维码自动切换配网规范实现；
3. TF 卡与大资源：内置 TF 卡入口页面（可浏览容量及 /OS、/GAMES、/APPS）；大型游戏走「轻引擎 .bin + TF 卡 /GAMES/<id>/ 流式资源包」；
4. 超长待机：支持关闭全部射频的低功耗休眠，且 A/B/OK 任意键可唤醒；
5. 任务栈按双核 Xtensa ESP32-S3 留足余量（空闲任务栈 ≥ 2048 B，常规任务 ≥ 4096 B），严禁栈溢出重启。
关键需求不明确时先询问，其余自主完成。
运行编译验证，严禁覆盖设备 Bootloader（0x0）、分区表（0x8000）与魔盒启动器（0xe70000），仅交付 esp32s3 单应用固件（≤ 14 MB，放入 sd_card_ready/OS/xx_<名称>.bin，资源包放入 sd_card_ready/GAMES/ 或 APPS/），并如实汇报编译结果、固件大小与未验证项。完成后主动询问是否刷机测试，未经确认不写入设备；我确认后使用 push_os_usb.py 免按键自动推送到 TF 卡并重启直进新固件。
```
