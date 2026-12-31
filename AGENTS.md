# Badge-5 LCD v2 多系统平台 · AI Agent 开发规范

本文是本工作区（Pocket MultiBoot 及所有适配 Badge-5 LCD v2 的多系统固件）AI 辅助开发的**唯一必读入口**。开始任何修改、移植、编译或烧录任务前，先按下方基线与路由表加载对应上下文。

---

## 一、平台与安全基线

- **目标硬件**：Badge-5 LCD v2（**ESP32-S3 N16R8**，16 MB Flash DIO 40 MHz，8 MB Octal PSRAM，ST7789 240×320 屏，ES8311 音频，**QMI8658A 六轴陀螺仪/加速度计**，**震动马达（GPIO 4）**，旋钮 + A/B 按键，1-bit SDMMC TF 卡，硬件自锁电源开关）。
- **核心架构（SD 卡多系统，严禁破坏）**：
  - 设备已安装 **魔盒启动器（Pocket MultiBoot）**（自定义 Bootloader + **14 MB 超大单系统槽位** 16 MB 分区表）。
  - **正常开机**直接进入当前激活系统（`ota_0`，**14 MB**）；**开机时按住 B 键（GPIO 48）约 0.2 秒**（或在任意系统中长按 B 键 ≥ 5 秒）进入 `launcher`（`0xe70000`，1.6 MB）全中文多系统启动器。
  - 所有新移植或新开发的系统，默认作为独立 `.bin` 镜像**通过 USB 免拔卡推送至 TF 卡 `/OS/` 目录**，**禁止**擅自整片擦除或覆盖 `0x0`（Bootloader）、`0x8000`（分区表）和 `0xe70000`（启动器），除非用户明确要求更新启动器或批量烧录新机。
- **单系统镜像体积硬约束**：
  - 放进 TF 卡 `/OS/` 的任何系统 `.bin` 必须针对 **`esp32s3`** 编译，且体积 **≤ 14 MB（`0x00E00000` 字节）**（启动器刷入前会自动校验 `magic=0xE9` 与 `chip_id=ESP32-S3`，拒绝非 S3 镜像）。
- **硬件事实优先级**：
  1. [docs/hardware-spec.md](docs/hardware-spec.md)（实测验证的权威硬件规格）
  2. [main/board_pins.h](main/board_pins.h)（启动器引脚定义）
  3. 已移植参考实现：`C:\Users\STG-DEV022\.gemini\antigravity\scratch\ai-passport-badge5\firmware\passport_device\main\board.cpp`
  4. 任务所需硬件细节若未在上述来源定义，必须直接询问用户，**不得猜测引脚或电气特性**。

---

## 二、已踩坑工程红线（必须遵守）

1. **SPI2 屏幕 DMA 中转**：ESP32-S3 上严禁把 PSRAM 帧缓存直接传给 `esp_lcd_panel_draw_bitmap()`；必须经过内部 RAM 分配的 `MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL` 条带缓冲中转，并使用 `on_color_trans_done` 信号量同步。
2. **ST7789 屏幕初始化**：必须使用 Badge-5 LCD v2 实测的 **11 组厂商寄存器（`0xB2~0xE1`）** 并开启 `esp_lcd_panel_invert_color(panel, true)`，否则会出现灰屏或偏色。
3. **外壳安全边距**：3D 打印外壳顶部会遮挡约 `16~20 px`、底部遮挡约 `8~12 px`，所有顶部标题与底部提示栏必须预留安全边距（建议顶部 `y >= 22`，底部 `y <= 292`）。
4. **单线程刷屏**：禁止在 USB 传输/网络/输入等后台任务里直接调用 `disp_flush()`；后台任务只更新状态标志与进度值，统一由主线程刷屏，防止 SPI DMA 死锁。
5. **旋钮与按键约束**：
   - 旋钮正交编码器每物理一格产生 **4 次跳变**，必须使用 **1 kHz `esp_timer` 采样**并以 `±4` 为一步（配 `~65 ms` 防连跳冷却；设为 `±2` 会转一格跳两格，5 ms 慢轮询会漏步）。实测 Badge-5 LCD v2 `QDEC_TABLE` 极性：**`accum >= +4` 为逆时针（UP / Vol+）**，**`accum <= -4` 为顺时针（DOWN / Vol-）**，严禁写反。
   - 输入扫描任务调用 `vTaskDelay` 时必须保证至少 `1 tick`（100 Hz 下 `pdMS_TO_TICKS(2)` 为 0，会饿死 CPU 触发看门狗）。
   - **严禁在 `esp_timer` 回调内执行休眠、刷屏或 Flash 写操作**：A 键长按 2s 进待机与 B 键长按 5s 写 `"MBOO"` 重启必须投递到独立 FreeRTOS 任务（栈 ≥ 4096 B）执行，否则会阻塞系统定时器触发看门狗。
   - Bootloader 触发键仅使用非 Strapping 引脚（`GPIO 48` B 键 + 一次性魔数 `"MBOO"` @ `0x00E6F000`），禁止使用 `GPIO 0 / 3 / 45 / 46`，也严禁让 A 键触发启动器（避免超长待机唤醒误进启动器）。
6. **TF 卡格式与换新卡自动转换规范（不限容量）**：
   - ESP32-S3 FATFS 仅支持 **FAT32**（不支持 exFAT/NTFS）；机内格式化统一使用 `FM_ANY` + `64 KB` 簇且**不做容量上限限制**（支持 64 GB ~ 256 GB+ 大卡），格式化任务须分配 `≥ 12 KB` 栈空间。
   - **换新卡 / 热插卡自动处理（魔盒启动器已内置）**：插入任意全新 / exFAT / 未格式化 TF 卡进入魔盒启动器（或在启动器内热插卡，每 2 秒自动感应）时，启动器自动执行：① 无容量限制转换为 FAT32 并自动创建 `/OS`、`/OS/.nvs`、`/GAMES`、`/APPS` 目录；② 若新卡 `/OS` 为空且当前 `ota_0` 有效，自动将当前主板运行系统备份一份到新卡 `/OS/01_<系统名>.bin`；③ 若插入的是已有固件的 FAT32 老卡，原样挂载读取，**绝不误格式化**。
7. **中文 UI 验收与多端展示名三处同步**：
   - 新增或修改系统中文展示名时，必须**三处同步**：① 启动器 [main/main.c](main/main.c) 的 `format_os_display_name()`；② 公共组件 [reference/tf_fast_format/tf_fast_format.c](reference/tf_fast_format/tf_fast_format.c) 的 `tf_format_os_display_name()`（并同步到各固件）；③ 将全部新增汉字加入 [gen_cn_font.py](gen_cn_font.py) 重新生成 `main/font_cn16.h`（若更新了启动器需单独刷 `0xe70000`）。
   - 固件内 LVGL 中文界面避免使用生僻特殊符号（如 `①②③`、冷门 Emoji 等精简字库常缺失的字符），优先用标准 ASCII 数字/标点（`1.`/`2.`）+ 已验证覆盖的常用汉字；编译通过不代表不缺字。
8. **Windows 编码与构建防踩坑**：
   - **严禁在 Windows PowerShell 5.1 中用 `Get-Content | Set-Content` 读写含中文的 `.c/.h` 源码**（会按系统默认编码破坏 UTF-8 导致中文引号粘连、GCC 语法报错）；文件复制用 `Copy-Item`，文本改写用 UTF-8 工具或 Python `encoding="utf-8"`。
   - 所有 `.bat` 脚本内容必须保持 **纯 ASCII**，中文交互菜单一律放到 Python 脚本中配合 `PYTHONUTF8=1` 输出。
   - 工程若使用 `idf_component.yml` / `managed_components`（如 `esp_audio_codec`），编译脚本**不得**强行设 `IDF_COMPONENT_MANAGER=0`；修改 `sdkconfig.defaults` 后必须删除工程根目录旧 `sdkconfig` 再重新配置编译，否则新参数不会生效。
9. **彻底去品牌与残留资源清查红线（改名 / 移植 / 定制必查）**：
   - 凡要求去品牌或改名的固件，**禁止只改屏幕文字**！交付前必须清查以下 6 处并全仓检索旧品牌关键词确认零残留：① `CMakeLists.txt` 的 `EMBED_FILES` 中所有内嵌语音/音频（`.rice` / `.adpcm` / `.pcm` / `.mp3` / `.wav`，如原厂欢迎词、关机语音、品牌播报）；② SoftAP 热点名与强制门户 HTML（`<title>`、标头、文案、链接、`User-Agent`）；③ BLE 广播名与 GATT/DIS 厂商型号字符串；④ UI 文案与默认个人资料；⑤ `CMakeLists.txt` 的 `project(...)` 名称（决定换新卡自动备份的 `01_<name>.bin` 文件名）；⑥ 固件内部版本/配网提示文案。
10. **USB 推送后防误复位与满载串口验机红线**：
    - `push_os_usb.py` 发送 `MB_BOOT` 后，启动器从 TF 卡读取并刷写 3~5 MB 系统到 `ota_0` 需 **20~35 秒**，期间**严禁触发串口 RTS/DTR 复位**（会打断烧写导致 `ota_0` 镜像残缺）。
    - 真机验机时须被动静默捕获串口至少 **35~45 秒**，确认已完整进入主界面且启动后 **≥ 8 秒** 内业务/Wi-Fi/语音线程均正常就绪、日志中 **`alloc_failed=0`**、无 `abort()` / 看门狗重启 / 反复重启，才能报告通过（严禁刚看到 `app_main` 就提前判断通过）。
11. **AAC1014 扬声器最佳音质与防流媒体卡顿规范（凡含音乐/语音固件必读）**：
    - 机载扬声器实测为 **AAC1014**（`10.6×14.5×4.3mm`，`8Ω / 0.8W / 2.5Vrms`，`F0=720Hz±10%`，异常音下限 `300Hz`），由单节锂电 `VBAT` 驱动 `NS4150B` + `ES8311`：驱动必须设 `.pa_voltage=3.7f, .codec_dac_voltage=3.3f`、零削波音量曲线（≤ -1 dB）、`8×240` I2S DMA、播歌纯 DAC 模式（关 ADC/I2S RX），并默认启用 **「通透人声」AAC1014 最佳 DSP 曲线**（4 阶 320 Hz 高通 + 740 Hz/-4 dB 腔体陷波 + 1.45 kHz/-1.5 dB 去闷 + 3.4 kHz/+4.5 dB 人声存在感 + 7.8 kHz/+4.8 dB 空气感 + 0.8 W 软限幅，支持 9 组实时无爆音音效切换）；在线音频流须严格保证 `TCP_WND ≤ RX_BA_WIN × 1440`（推荐 `DYNAMIC_RX=32 / RX_BA_WIN=16 / TCP_WND=14400`、`WIFI_PS_NONE`、`256 KB` PSRAM 环缓与 Core 1 拉流解码，完整参数表见 [docs/hardware-spec.md](docs/hardware-spec.md) 第 4 节）。
12. **隐私与安全**：禁止提交或外发 Wi-Fi 密码、API Token、设备 MAC 身份备份文件（`Pocket-Backups/`）及未脱敏日志。

---

## 二之二、新固件必须遵守的产品与体验规范（强制）

所有基于本平台新开发或移植的独立系统固件，必须同时满足以下 7 项强制产品规范（详细实现模板见 [docs/os-porting-guide.md](docs/os-porting-guide.md)）：

1. **烧入新固件后自动重启并直接进入新固件页面**：
   - 通过多系统启动器切换或 USB 刷入/推送新固件完成后，必须自动切换启动分区到 `ota_0` 并执行 `esp_restart()`，直接进入新固件的主页面，不得停留在启动器或黑屏等待手动重启。
2. **内置「TF魔盒应用」页面（小游戏 / 实用应用 / 系统直切承载页）**：
   - **一级显眼入口（硬性必检，严禁隐藏）**：每个新固件必须在**一级主菜单 / 应用列表首屏（无需翻多页，严禁藏在二级设置或隐藏长按组合键里）**提供独立且显眼的 **「TF魔盒应用」** 图标/菜单项（1-bit SDMMC：`CLK=45, CMD=47, D0=21`，FAT32 `/sdcard`），用户开机进菜单一眼可见、点 OK 直达，用于浏览 TF 卡容量、`/APPS/`、`/GAMES/` 以及 `/OS/` 目录。
   - **固件内换新卡弹窗极速格式化（硬性必检）**：统一复用公共组件 [reference/tf_fast_format](reference/tf_fast_format/include/tf_fast_format.h)（`tf_sd_mount_checked` + `tf_fast_format_fat32` + `tf_backup_running_os_if_empty`）。在「TF魔盒应用」中尝试挂载 TF 卡时，若返回 `TF_MOUNT_BAD_FS`（卡已插入但为 exFAT / 未格式化 / GPT 等非 FAT32 格式），**必须弹出二级确认框（「检测到新卡(非FAT32)，是否格式化为 FAT32？」— 默认高亮取消防误格，选确认格式化后执行）**，严禁静默清空；用户确认后通过 32 KB 内部 DMA 突发极速格式化（64G 约 4 秒、128G 约 9 秒、256G 约 18 秒）并实时显示进度条，自动创建 `/OS`、`/OS/.nvs`、`/GAMES`、`/APPS` 并备份当前系统到新卡 `/OS/01_<name>.bin`（仅当 `/OS` 为空时），老 FAT32 卡绝不触发。
   - **点选固件直接切入启动协议**：固件须在 `sdkconfig.defaults` 开启 `CONFIG_FATFS_LFN_HEAP=y`（支持长文件名）；在「TF魔盒应用」中点选 `/sdcard/OS/<目标>.bin` 时，弹出二级确认菜单（**「确认进入新系统？」**，提供 **「确认进入 / 取消返回」**，支持旋钮和 A/B 切换选择、OK 确认）；用户选择确认进入后，向 `/sdcard/OS/AUTOBOOT.TXT` 写入该文件名并卸载 `/sdcard`，再向 Flash `0x00E6F000` 写入 4 字节 `"MBOO"` 并调用 `esp_restart()`；魔盒启动器开机读到 `AUTOBOOT.TXT` 会自动删除该文件、备份当前系统 NVS、恢复目标系统 NVS、刷写 `ota_0` 并直接重启进入选中固件。
   - **目录隔离与持久化存储红线（防丢资料必读）**：
     - 除写入 `/sdcard/OS/AUTOBOOT.TXT` 触发直切外，严禁修改或删除 `/sdcard/OS/` 下的任何固件与 `.nvs`/`.history`/`.favorites` 文件；
     - **NVS 独立存档按「去编号核心名」绑定**：魔盒启动器切系统时自动将 24 KB `nvs` 分区按去前缀核心名备份/恢复至 `/sdcard/OS/.nvs/<核心名>.nvs`（如 `01_PassportOS.bin`、`04_PassportOS.bin` 统一绑定 `PassportOS.nvs`），确保删除其他固件自动重排编号后**绝不丢失 Wi-Fi 与文本资料**；
     - **严禁依赖私有 Flash `storage` / `spiffs` 分区存用户资料**：移植第一步必须将本仓库根目录的标准 16 MB `partitions.csv`（`nvs 24 KB`、`ota_0 14 MB @ 0x20000`、`launcher 1.6 MB @ 0xe70000`）覆盖目标工程旧 4 MB 分区表，**无 Flash SPIFFS/storage/companion 等私有分区**！只读小资源编入 `.rodata`，所有超过 NVS 容量的文件（头像、名片图片、录音、存档、大资源）**必须存到 TF 卡 `/sdcard/APPS/<系统名>/` 或 `/sdcard/GAMES/<game_id>/`**，否则掉电或跨系统切换后无法保存或直接崩溃；
     - **文件名编码与统一展示名规范**：`/sdcard/OS/` 下 `.bin` 镜像文件名一律保持**纯 ASCII**（如 `01_PassportOS.bin`），避免不同固件 FATFS 编码不一致导致乱码或直切失效；魔盒启动器与各固件「TF魔盒应用」统一调用 `tf_format_os_display_name()` 渲染完全一致的中文展示名（如 `01 AI护照多宝箱`、`02 直播电视`、`03 工作工具箱`、`04 对讲机`、`05 小智AI对话机器人`，写入 `AUTOBOOT.TXT` 仍保留原 ASCII 文件名）；
     - **删除固件体验规范**：在魔盒启动器删除固件后必须自动重排编号并**停留在启动器列表页**，不得自动跳出进入系统；USB 协议同时支持 `MB_LIST <子目录>` 与 `MB_DEL <相对路径>`。
3. **电池电量与充电状态检测（强制标配）**：
   - 状态栏或系统页必须实时显示电池电量百分比与充电状态，严格使用 Badge-5 LCD v2 实测引脚（参考 [main/battery.c](main/battery.c)）：
     - `VBAT_ADC = GPIO 7`（`ADC1_CHANNEL_6`，12-bit，12 dB 衰减，Curve-Fitting 校准，1:1 分压 `Vbat = Vadc × 2 × 1016 / 1000` 实测分压补偿；**必须**跨时间分散采样 ≥ 32 点去极值均值 + EMA 低通滤波 + **实测带载锂电曲线（3.28V=0% ~ 4.16V=100%，对齐 4.178V 满电与 3.27V 关机）+ 放电单调防反弹 + `RTC_NOINIT_ATTR` 软重启继承**；无 Wi-Fi 轻载启动器查表时加 `-40 mV` 轻载补偿，确保与运行态固件电量对齐）。
     - `CHG_STAT = GPIO 42`（TP4056 `STDBY` 脚，低电平表示充满；注意本板未将 `VDDUSB` 或 `TP4056 CHRG` 接入主控 GPIO，未接电池或电压越界时显示 `USB`）。
     - **USB 插拔与充电检测防踩坑铁律**：
       - **严禁**使用 `usb_serial_jtag_is_connected()` 判断拔线（ESP32-S3 拔线后会锁死返回 `true`）；必须比对 `USB_SERIAL_JTAG.fram_num.sof_frame_index` 在 ≥ 5 ms 窗口前后是否递增（插电脑 USB 每秒 +1000，拔线瞬间冻结），拔线后立即重置电压低点基准。
       - 充电态统一按三条件组合判定：`GPIO 42 == 0`（已充满）|| `USB SOF 帧递增`（插电脑）|| `滤波电压相对运行低点抬升 ≥ 60 mV`（插纯手机充电头，电量 < 85% 时触发）；**严禁**用静态电压阈值（如 `>= 4.14 V`）判断充电，防止满电拔线后闪电图标不灭。
     - **电量百分比内嵌电池图标 + 手机式充电动画（强制标配）**：状态栏电池必须采用**「百分比直接绘制在电池胶囊内部」**的手机风格（推荐 `38×16 px` 圆角胶囊 + 深色高对比内底 + 白色居中百分比数字叠加在填充条之上，确保任何电量与皮肤背景下都清晰可读，不再把百分比文字单列在电池外侧）；充电时胶囊左侧显示金色闪电（⚡）+ 胶囊内绿色动态流动填充条，充满后定格满格绿色 + 闪电 + `100%`，拔线后 2 秒内灭闪电切回普通电量条，电量 `≤ 20%` 时切换红色低电警示。
4. **超长待机 & 快捷返回魔盒启动器（强制标配）**：
   - **全机按键与旋钮方向规范（永久框死）**：
     - **旋钮（`ENC_A=38, ENC_B=40`）**：菜单/翻页时 **顺时针 = 向下翻（DOWN）**、**逆时针 = 向上翻（UP）**；**旋钮按压（`OK=39`）= 确认**；涉及**音量调节**时 **顺时针 = 音量减小（-）**、**逆时针 = 音量增加（+）**；
     - **A/B 单击导航规范（永久框死）**：**A 键（`GPIO 1`）单击 = 返回上一页**；**B 键（`GPIO 48`）单击 = 返回首页**（主界面/应用首页，任意子页均须支持一键直回首页并在屏幕底栏清晰标注 `A 返回 / B 首页`；仅在游戏核心战斗等强操作场景经用户明确另行指定键位时例外，菜单与子页面仍须严格遵守）；
     - **长按功能（永久框死，与单击互斥）**：**A 键（`GPIO 1`）长按 `1.5~2 秒`** = 进入零射频超长待机（无重启瞬时唤醒）；**B 键（`GPIO 48`）长按 `≥ 5 秒`** = 提示 1 秒后写 `"MBOO"` 自动重启进魔盒启动器（按键状态机必须**松手触发单击、达长按阈值触发长按并吞掉松手事件**，防止长按进休眠或回启动器时误触发返回/回首页）。
   - **无感自动息屏（默认 5 分钟，仅关屏不休眠，强制标配）**：
     - **与深度/超长待机职责分离**：日常无操作默认 **5 分钟**后自动进入「无感自动息屏」——仅关闭 `GPIO 14` 背光、发送 ST7789 `DISPOFF (0x28)` & `SLPIN (0x10)` 并暂停主循环 SPI 刷屏，**绝不进入 CPU 睡眠、绝不断开 Wi-Fi、绝不中断后台音乐播放与后台计时/提醒**（适合息屏听歌与桌面挂机省电）。
     - **防误触唤醒与设置项**：息屏后任意按键或旋钮动作**优先毫秒点亮屏幕并吞掉首次按键**（防止亮屏误触发暂停、返回或切歌）；在系统设置提供二级选择页（`30 秒 / 1 分钟 / 2 分钟 / 5 分钟 [默认] / 永不`，NVS 持久化）；手电筒、桌面摆件/常亮钟面、双码配网/登录扫码页自动暂缓息屏；后台提醒到点或长按 B ≥ 2 秒回启动器时自动亮屏。
   - **长按 A 键（`GPIO 1`，1.5~2 秒）→ 两级防过放超长待机（短时瞬醒 + 过夜自动微安级 Deep Sleep）**：
     - **平时严禁自动进入超长待机**；仅当用户主动长按 A 键 `1.5~2 秒` 时进入**一级零射频 Light Sleep**，或电池供电检测到电压连续 5 秒 **`≤ 3.42 V`** 时强制进入**二级真 Deep Sleep 防锂电保护板 0V 锁死**。
     - **外设彻底隔离动作**：停止并反初始化 Wi-Fi/NimBLE 射频；停止 `1 kHz` 旋钮采样定时器；休眠 ES8311 并用 ESP32-S3 硬件睡眠隔离（`gpio_sleep_sel_en` + `GPIO_MODE_DISABLE`）隔离 I2S/I2C/SPI/SDMMC/编码器引脚；对 QMI8658A 写 `CTRL7=0x00` 强制下电；拉低背光 `GPIO 14 = 0`、功放 `GPIO 3 = 0`（`gpio_hold_en`）、震动 `GPIO 4 = 0`（`gpio_hold_en`）；卸载 TF 卡；**等待 A 键松手后再武装唤醒**。
     - **两级自动切换防过夜抽干（硬件防锁死铁律）**：① **一级待机（0~2 小时，短时放口袋）**：`esp_light_sleep_start()` 开启 `A/OK/B`（`GPIO 1/39/48`）全键低电平唤醒 + **每 30 分钟静默定时巡检电池电压**，按键后**严禁 `esp_restart()`**，直接毫秒级无缝恢复原页面；② **二级真 Deep Sleep（待机超 2 小时未插电，或电压 ≤ `3.42 V`）**：因 Light Sleep 仍须给 8 MB Octal PSRAM 供电，放一整夜易触发电池保护板 0V 锁死（物理开关也失灵、需插 USB 激活），自动调用 `bsp_audio_prepare_deep_sleep()` + `bsp_display_prepare_deep_sleep()` + `rtc_gpio_pullup_en(GPIO_NUM_1)` + `esp_sleep_enable_ext0_wakeup(GPIO_NUM_1, 0)` 进入真 **`esp_deep_sleep_start()`**（彻底断电 PSRAM/CPU，微安级待机，按 **A 键** 或拨电源开关随时开机；开机须先 `rtc_gpio_deinit(GPIO_NUM_1)` 与 `gpio_hold_dis`）。
   - **长按 B 键（`GPIO 48`，超过 5 秒）→ 提示 1 秒后直接自动重启进入魔盒启动器**：
     - 任意运行中的系统固件必须监听 B 键（`GPIO 48`）持续按下 ≥ 5 秒（建议按住 2 秒起在屏幕顶部或弹窗提示「继续按住将返回魔盒启动器」）；
     - 达到 5 秒后，屏幕提示 **「正在返回魔盒启动器...」** 停留 1 秒，向 Flash 地址 `0x00E6F000` 写入 4 字节一次性魔数 `"MBOO"`（`esp_flash_erase_region(NULL, 0x00E6F000, 4096)` + `esp_flash_write(NULL, "MBOO", 0x00E6F000, 4)`），随后调用 `esp_restart()`，Bootloader 会自动识别并擦除该标志，**免按键直接重启进入魔盒启动器**。
5. **统一双二维码 Wi-Fi 配网规范（凡涉及联网固件必用，严禁保留纯文字配网页）**：
   - 任何需要 Wi-Fi 配网的新固件或移植固件（即使原开源仓库自带文本 AP 配网页），**严禁只显示纯文字热点名/IP**！必须复用 [reference/WiFi-Portal-Kit](reference/WiFi-Portal-Kit/接入说明.md) 或按同等交互实现**两步自动双二维码配网**：
     1. 开机自动优先用 NVS 静默重连；未配网或重连失败时**自动进入「双码配网 1/2」**，展示 WPA2-PSK 热点直连二维码（`WIFI:T:WPA;S:<SSID>;P:<PASS>;;`，白底静区 ≥ 4 模块）；
     2. 监听到手机连上热点（`WIFI_EVENT_AP_STACONNECTED`）后**自动切至「双码配网 2/2」**，展示配网网页二维码（`http://192.168.4.1/`），手机扫码提交家庭 Wi-Fi 密码后自动保存并重连；
     3. 配网凭据统一读写默认 NVS **`wifi_portal/station_v1`**（`struct { uint8_t ssid[32]; uint8_t password[64]; }`，若原项目有私有 Wi-Fi 存档可双写同步），任务栈 ≥ 6 KiB，并支持在设置页随时触发重新配网；
     4. **配网页禁止锁死交互**：配网界面仍必须保留底部快捷入口（如「皮肤 / 魔盒 / 菜单」）及长按 B 5s 回启动器，确保无网环境下也能切系统或调设置。
6. **大型游戏 / 大资源分离规范（支持 50 MB ~ 数 GB 游戏）**：
   - **代码与资源彻底分离**：游戏引擎/逻辑编译为 `.bin`（≤ 14 MB，建议 ≤ 4 MB 以便秒切系统）；**禁止**把大图片、动画、BGM、配音、全量字库编进 Flash。所有大资源统一放 TF 卡 `/sdcard/GAMES/<game_id>/`（含 `manifest.json`、`sprites/`、`maps/`、`audio/`、`fonts/`、`saves/`），严禁触碰 `/sdcard/OS/`。
   - **8 MB PSRAM 按场景流式加载**：严禁一次性加载全部资源；按关卡/场景用 `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` 加载（安全占用 ≤ 6.5 MB），切关先释放上一关内存；长音频/BGM 从 TF 卡环形缓冲流式播放；大量小图打成 `.pak` 单包减少 `fopen` 卡顿；缺资源包时给出中文提示不得崩溃。
7. **ESP32-S3 双核 Xtensa 任务栈、LVGL 内存分配与 8 MB PSRAM 卸载规范（防「内存不足」与崩溃重启铁律）**：
   - **任务栈余量**：双核 Xtensa ESP32-S3 的寄存器窗口保存帧显著大于单核 RISC-V ESP32-C3，严禁沿用 C3 的极限小栈：`CONFIG_FREERTOS_IDLE_TASK_STACKSIZE` 必须 **≥ 2048 B**，`CONFIG_ESP_MAIN_TASK_STACK_SIZE` **≥ 8192~16384 B**，常驻按键/串口/心跳/音频等业务任务栈 **≥ 4096 B**，含 LVGL/网络/日志打印的调度任务 **≥ 8192~12288 B**，防止开机或按键交互时触发栈溢出重启。
   - **LVGL 内存池防踩坑红线（最高频故障根因！）**：
     - **LVGL 9**：**严禁**使用 `CONFIG_LV_USE_BUILTIN_MALLOC=y` + 大 `LV_MEM_SIZE_KILOBYTES`（如 128 KB）！内置池是静态 `.bss` 数组，会直接吃掉 128 KB **内部 SRAM**，导致后续调用 NVS/Flash 的大栈线程（如 27 KB 语音/TLS 线程）报 `alloc_failed caps=0x804` → 界面显示 **「内存不足」**（即便 PSRAM 还剩 8 MB）！必须启用 **`CONFIG_LV_USE_CLIB_MALLOC=y`** 配合 **`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512`**（或 `≤ 1024`），让所有 LVGL 对象自动落入 8 MB PSRAM，同时为任务栈与 DMA 释放 +128 KB 连续内部 SRAM。
     - **LVGL 8 / 自定义堆池**：显式用 `heap_caps_malloc(≥ 128 KB, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)` 分配到 PSRAM，**严禁**保留 22~25 KB 小池（切换皮肤或创建多页面会触发 `LV_ASSERT_HANDLER abort()` 崩溃重启）！
   - **8 MB Octal PSRAM 卸载与 Wi-Fi 缓冲成套配置**：
     - 凡同时启用 Wi-Fi + BLE/TLS/LVGL/语音编解码的固件，**必须**在 `sdkconfig.defaults` 成套开启：
       - `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512`（或 `≤ 1024`）、`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`、`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`、`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`（启用 BLE 时）；
       - **Wi-Fi PSRAM 缓冲成套参数（防 `#error WIFI_RX_BA_WIN` 编译失败）**：开启 `SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` 后，必须把旧 C3 的极小缓冲放大为 `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=10`、`CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=16`、`CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=16`、`CONFIG_ESP_WIFI_RX_BA_WIN=12`、`CONFIG_ESP_WIFI_MGMT_SBUF_NUM=12`；
       - 修改 `sdkconfig.defaults` 后务必删除旧 `sdkconfig` 再编译。
     - **DMA 例外**：ESP32-S3 SDMMC 与 SPI 屏幕 DMA 无法直接读写 PSRAM，TF 卡读写/格式化缓冲与刷屏条带缓冲必须用内部 DMA 内存（`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`）且设置 `CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n`，避免退化为 512 字节单扇区读写导致卡顿。
   - **内存验收标准**：严禁只看 `esp_get_free_heap_size()`；必须核对 `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)` 有充足余量且开机进入完整业务态后 `alloc_failed=0`。

---

## 三、按任务加载上下文路由表

| 任务类型 | 修改前必读文件 |
| --- | --- |
| 新开智能体开发新玩法（可直接复制提示词） | [docs/agent-prompt.md](docs/agent-prompt.md) |
| 硬件引脚、屏幕、音频、TF 卡、按键 | [docs/hardware-spec.md](docs/hardware-spec.md)、[main/board_pins.h](main/board_pins.h) |
| 移植新开源固件到 TF 卡 `/OS/` | [docs/os-porting-guide.md](docs/os-porting-guide.md)、[docs/hardware-spec.md](docs/hardware-spec.md) |
| 新固件接入 Wi-Fi 配网（双二维码） | [reference/WiFi-Portal-Kit/接入说明.md](reference/WiFi-Portal-Kit/接入说明.md)、[reference/WiFi-Portal-Kit/components/wifi_portal/include/wifi_portal.h](reference/WiFi-Portal-Kit/components/wifi_portal/include/wifi_portal.h) |
| 固件内 TF 新卡弹窗极速转 FAT32 | [reference/tf_fast_format/include/tf_fast_format.h](reference/tf_fast_format/include/tf_fast_format.h)、[reference/tf_fast_format/tf_fast_format.c](reference/tf_fast_format/tf_fast_format.c) |
| 新固件接入原生 exFAT 内存卡直读 | [reference/fatfs_exfat/README.md](reference/fatfs_exfat/README.md)、[reference/fatfs_exfat/fatfs/CMakeLists.txt](reference/fatfs_exfat/fatfs/CMakeLists.txt) |
| 交付前自动红线质检 / PC 端界面预览 | [tools/platform_guard.py](tools/platform_guard.py)、[tools/badge5_sim/sim.py](tools/badge5_sim/sim.py) |
| 修改多系统启动器 UI / 菜单 / 删除 / 备份 | [main/main.c](main/main.c)、[main/display.c](main/display.c)、[main/input.c](main/input.c)、[gen_cn_font.py](gen_cn_font.py) |
| 修改启动器刷写 / NVS 隔离 / USB 直传 | [main/flasher.c](main/flasher.c)、[main/sdcard.c](main/sdcard.c)、[main/usb_sync.c](main/usb_sync.c)、[push_os_usb.py](push_os_usb.py) |
| 修改 Bootloader 或 16 MB 分区布局 | [partitions.csv](partitions.csv)、[bootloader_components/main/bootloader_start.c](bootloader_components/main/bootloader_start.c) |
| 批量烧录新机或安装到 COM 口 | [batch_flash.py](batch_flash.py)、[install_multiboot.py](install_multiboot.py)、[批量烧录新机.bat](批量烧录新机.bat) |

---

## 四、编译环境与免拔卡部署标准命令（跨电脑通用）

- **ESP-IDF 5.5 自动定位**：优先读取环境变量 `%IDF_PATH%`，其次查找 `%USERPROFILE%\esp\esp-idf` 或 `C:\Espressif\frameworks\esp-idf-v5.5*`（Windows PowerShell 若受执行策略限制，统一通过 `cmd /c` 调用 `export.bat`）。
- **Xtensa S3 工具链**：若 `export.bat` 未自动将 `xtensa-esp32s3-elf-gcc` 加入 `PATH`，自动查找 `%USERPROFILE%\.espressif\tools\xtensa-esp-elf\*\xtensa-esp-elf\bin` 并前置加入 `PATH`。
- **Python（含 `esptool` / `pyserial`）**：优先使用 `%USERPROFILE%\.espressif\python_env\idf*_env\Scripts\python.exe`，否则使用系统 `python`（缺依赖时执行 `pip install esptool pyserial`）。
- **串口自动识别**：设备为 ESP32-S3 USB Serial/JTAG（`VID:PID = 303A:1001`），换电脑后 COM 口号会变化，请动态扫描串口而非写死 `COM12`。
- **网络代理规则**：如本机开启了 Windows 系统代理（注册表 `ProxyServer`），克隆 GitHub 时走该代理；拉取乐鑫国内组件镜像直连更快。

常用操作（位于本仓库根目录）：
- **新机批量烧录（无需装 ESP-IDF，有 Python 即可）**：双击 `批量烧录新机.bat`（自动找 Python、自动装依赖、自动识别 ESP32-S3 串口）。
- **免拔卡全自动推送系统与游戏资源包到 TF 卡（增量跳过已同步文件）**：
  ```powershell
  python push_os_usb.py --sync-all
  # 或单独推送单个固件：
  python push_os_usb.py --port <COM口> <新系统.bin>
  ```
- **交付前自动红线质检（零依赖，每次编译/改名后必跑）**：
  ```powershell
  python tools/platform_guard.py --project <目标固件工程目录>
  ```
- **PC 端 240×320 外壳安全区可视化模拟器（零依赖）**：
  ```powershell
  python tools/badge5_sim/sim.py
  ```
- **仅重编并更新启动器 / Bootloader**：在已激活 ESP-IDF 环境中执行 `idf.py app` / `idf.py bootloader`（已集成 `components/fatfs` 原生 exFAT + `display.c` 40 MHz 脏行局部刷屏）。

### 换电脑迁移清单
只需把整个 `pocket-multiboot` 文件夹拷到 U 盘、网盘或推送到你的私有 Git 仓库：
- **只用来批量烧录新机 / USB 传系统**：新电脑无需装 ESP-IDF，装好 Python 3 后直接双击 `批量烧录新机.bat` 即可自动补齐 `esptool`/`pyserial` 并开始烧录。
- **还要继续移植编译新固件**：新电脑装好 ESP-IDF 5.5 后，打开本目录并让 AI 智能体读取 `AGENTS.md` 即可无缝续接。

---

## 五、必须执行的验证与交付格式

- **不得把编译通过描述为真机验证通过**。每次完成固件开发或移植，必须逐项核对：
  1. 目标架构为 `esp32s3`，已同步 16 MB `partitions.csv`，生成的 `.bin` 大小 **≤ 14 MB**；
  2. **内存红线已落实**：LVGL 9 开 `CLIB_MALLOC` + `ALWAYSINTERNAL<=1024`（或 LVGL 8 池 ≥128 KB 放 PSRAM），Wi-Fi PSRAM 成套缓冲配置完整；
  3. **体验规范全覆盖**：电量百分比内嵌电池胶囊 + USB SOF 充电检测、联网固件配双二维码配网 + `wifi_portal/station_v1`、首屏「TF魔盒应用」含换新卡弹窗格式化与二级直切菜单、**A 单击返回上一页 / B 单击返回首页**、**默认 5 分钟无感自动息屏（仅关屏不断网不停歌）**、A 长按 2s 零射频瞬醒 / B 长按 5s 回启动器；
  4. **彻底去品牌、三处同步与自动质检通过**：已核查 `EMBED_FILES` 语音、BLE、热点、HTML、`project()` 零旧品牌残留；若新增系统名，已同步启动器 `main.c`、`tf_fast_format.c` 和 `gen_cn_font.py` 字库，并执行 `python tools/platform_guard.py --project <工程目录>` 确认 `0 errors`；
  5. **推送与满载验机**：若涉及烧录或 USB 推送，**无需再让用户手动按住 B 键**（`push_os_usb.py` 已内置免按键进入启动器 + 推送 + 自动重启直进新系统）；`MB_BOOT` 后静等 35~45 秒严禁 RTS/DTR 复位，实测串口开机 ≥ 8 秒后确认 `alloc_failed=0`、无崩溃重启。
- 最终交付汇报格式：

```text
Build: PASS / FAIL / NOT RUN
Binary Size: <实际大小> / 14.00 MB (ota_0)
Device / USB Push: PASS / FAIL / NOT RUN
Unverified: 仍需真机上电、音频、按键或网络确认的事项
```
