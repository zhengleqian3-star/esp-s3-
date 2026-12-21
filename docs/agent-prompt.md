# AI 智能体精简高速开发提示词（Badge-5 LCD v2 / 魔盒多系统平台）

所有详细硬规范已沉淀在仓库根目录 [AGENTS.md](../AGENTS.md) 及可复用组件中，无需在提示词里重复长篇大论。新开智能体时按场景复制下方精简版即可（更快进入开发、直接复用现成组件不重复造轮子）。

## 场景一：移植开源固件（GitHub / Gitee）

```text
先克隆/拉取多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3- ，只读 AGENTS.md（其他文档按需再看），把下面项目移植到 Badge-5 LCD v2（ESP32-S3 N16R8，16MB Flash + 8MB PSRAM）：
【这里贴 GitHub / Gitee 链接】

执行原则（求快求稳，不重复造轮子）：
1. 直接复用仓库现成组件，不要从零重写：电量抄 main/battery.c，TF魔盒应用与换新卡弹窗格式化抄 reference/tf_fast_format/，联网配网抄 reference/WiFi-Portal-Kit/；
2. 严守 AGENTS.md 红线：首屏一级入口放「TF魔盒应用」、A上/长按2s零射频瞬醒待机、B下/长按5s回启动器、旋钮顺下逆上（音量顺减逆加）、FATFS 开 UTF-8 且关 ALLOC_PREFER_EXTRAM、开启 8MB PSRAM 卸载、大文件存 TF 卡不碰 Flash SPIFFS、中文字库 0 缺字；
3. 严禁覆盖 0x0 / 0x8000 / 0xe70000，只编 esp32s3 单应用固件（≤ 14MB，优先增量编译 idf.py app），输出到 sd_card_ready/OS/xx_<纯ASCII名>.bin；汇报结果与未验证项，等我确认后用 push_os_usb.py 推送并抓开机日志。
```

## 场景二：从零开发新玩法 / 小游戏 / 实用应用

```text
先克隆/拉取多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3- ，只读 AGENTS.md（其他文档按需再看），然后先问我要做什么新玩法。

开发原则（精简高效，直接复用）：
1. 保留已有修改，新开目录/分支开发；重新设计 UI（不照搬 demo，中文字库 0 缺字），明确不了的需求先问我，其余自主快速推进；
2. 直接复用仓库现成驱动组件（main/battery.c 电量、reference/tf_fast_format/ 首屏「TF魔盒应用」与换卡弹窗格式化、reference/WiFi-Portal-Kit/ 双码配网），严格落实 AGENTS.md 中的按键/旋钮方向、A 2s 瞬醒待机、B 5s 回启动器、UTF-8 FATFS 与 8MB PSRAM 卸载；
3. 严禁覆盖 0x0 / 0x8000 / 0xe70000，仅交付 esp32s3 单应用固件（≤ 14MB，输出到 sd_card_ready/OS/xx_<纯ASCII名>.bin），汇报测试结果与未验证项，等我确认后再用 push_os_usb.py 推送烧录。
```
