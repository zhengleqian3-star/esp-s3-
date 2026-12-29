# AI 智能体精简高速开发提示词（Badge-5 LCD v2 / 魔盒多系统平台）

所有详细硬规范已沉淀在仓库根目录 [AGENTS.md](../AGENTS.md) 及可复用组件中，无需在提示词里重复长篇大论。新开智能体时按场景复制下方精简版即可（更快进入开发、直接复用现成组件不重复造轮子）。

## 场景一：移植开源固件（GitHub / Gitee）

```text
先克隆/拉取多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3- ，只读 AGENTS.md（其他文档按需再看），把下面项目移植到 Badge-5 LCD v2（ESP32-S3 N16R8，16MB Flash + 8MB PSRAM）：
【这里贴 GitHub / Gitee 链接】

执行原则（求快求稳，防返工）：
1. 直接复用仓库现成组件与 16MB partitions.csv，不重复造轮子：电量抄 main/battery.c（百分比画在电池胶囊内 + USB SOF 检测），首屏放「TF魔盒应用」（抄 reference/tf_fast_format/），联网必做双二维码配网（抄 reference/WiFi-Portal-Kit/，禁留纯文字配网页，同步 wifi_portal/station_v1）；
2. 严守内存与硬件红线：LVGL 9 必用 CLIB_MALLOC + SPIRAM_MALLOC_ALWAYSINTERNAL=512（严禁 BUILTIN_MALLOC 占内部 SRAM 报内存不足），LVGL 8 池 ≥128KB 放 PSRAM；开 Wi-Fi PSRAM 成套缓冲（RX_BA_WIN=12），改 sdkconfig.defaults 必删旧 sdkconfig；旋钮 1kHz（+4 逆时针上/加音量，-4 顺时针下/减音量，OK 确认），A 单击返回上一页、B 单击返回首页（松手触发不与长按冲突），A 长按 2s 零射频瞬醒、B 长按 5s 独立任务回启动器，FATFS 开 LFN 关 ALLOC_PREFER_EXTRAM，大文件存 TF 卡不碰 Flash SPIFFS；
3. 交付清查：若改名/去品牌，彻底清查 EMBED_FILES 语音、BLE、热点/HTML、默认资料与 project()；新增中文名同步启动器 main.c + tf_fast_format.c + gen_cn_font.py（0 缺字）；Windows 下严禁用 PowerShell Get/Set-Content 改中文源码；
4. 严禁覆盖 0x0 / 0x8000 / 0xe70000，只编 esp32s3 单应用（≤ 14MB）输出到 sd_card_ready/OS/xx_<纯ASCII名>.bin；汇报结果与未验证项，等我确认后用 push_os_usb.py 推送，静等 35~45s（不复位）抓满开机 ≥8s 日志确认 alloc_failed=0。
```

## 场景二：从零开发新玩法 / 小游戏 / 实用应用

```text
先克隆/拉取多系统平台仓库：https://github.com/zhengleqian3-star/esp-s3- ，只读 AGENTS.md（其他文档按需再看），然后先问我要做什么新玩法。

开发原则（精简高效，一次过）：
1. 保留已有修改，新开目录/分支开发，直接复制仓库 16MB partitions.csv；重新设计 UI（不照搬 demo，0 缺字，不用 ①② 等生僻符号），关键玩法交互先问我，其余自主推进；
2. 直接复用现成组件并严守 AGENTS.md 红线：电池百分比内嵌胶囊（main/battery.c）、首屏「TF魔盒应用」与换卡弹窗格式化（reference/tf_fast_format/）、联网必用双二维码配网（reference/WiFi-Portal-Kit/）、旋钮 1kHz 实测极性 + OK 确认、A 单击返回上一页 / B 单击返回首页（松手触发不与长按冲突）、A 2s 瞬醒 / B 5s 回启动器、LVGL 9 CLIB_MALLOC + PSRAM 卸载 + Wi-Fi 成套缓冲、UTF-8 FATFS 关 ALLOC_PREFER_EXTRAM；
3. 严禁覆盖 0x0 / 0x8000 / 0xe70000，只编 esp32s3 单应用（≤ 14MB）输出到 sd_card_ready/OS/xx_<纯ASCII名>.bin；新增中文名同步启动器/tf_fast_format/字库；汇报结果与未验证项，等我确认后再 push_os_usb.py 推送并静等 35~45s 抓开机 ≥8s 日志验零 alloc_failed。
```

## 可选附加句（定制改名 / 换皮肤 / 改 A/B 键时直接粘在末尾）

```text
附加定制：名称改为【新名称】并同步启动器与 TF魔盒应用字库；彻底删除原品牌所有文字、热点/BLE 名及 EMBED_FILES 语音；默认遵守 A 单击返回上一页、B 单击返回首页（如需游戏内特殊战斗键位再另行说明，长按规则不变）；UI 做成【如：Gia/Clau/双子/Grok 四套皮肤可选】。
```
