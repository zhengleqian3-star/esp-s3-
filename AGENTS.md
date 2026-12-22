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
   - 旋钮正交编码器每物理一格产生 **4 次跳变**，必须以 `±4` 为一步（设为 `±2` 会导致转一格跳两格）。
   - 输入扫描任务调用 `vTaskDelay` 时必须保证至少 `1 tick`（100 Hz 下 `pdMS_TO_TICKS(2)` 为 0，会饿死 CPU 触发看门狗）。
   - Bootloader 触发键仅使用非 Strapping 引脚（`GPIO 48` B 键 + 一次性魔数 `"MBOO"` @ `0x00E6F000`），禁止使用 `GPIO 0 / 3 / 45 / 46`，也严禁让 A 键触发启动器（避免超长待机唤醒误进启动器）。
6. **TF 卡格式与换新卡自动转换规范（不限容量）**：
   - ESP32-S3 FATFS 仅支持 **FAT32**（不支持 exFAT/NTFS）；机内格式化统一使用 `FM_ANY` + `64 KB` 簇且**不做容量上限限制**（支持 64 GB ~ 256 GB+ 大卡），格式化任务须分配 `≥ 12 KB` 栈空间。
   - **换新卡 / 热插卡自动处理（魔盒启动器已内置）**：插入任意全新 / exFAT / 未格式化 TF 卡进入魔盒启动器（或在启动器内热插卡，每 2 秒自动感应）时，启动器自动执行：① 无容量限制转换为 FAT32 并自动创建 `/OS`、`/OS/.nvs`、`/GAMES`、`/APPS` 目录；② 若新卡 `/OS` 为空且当前 `ota_0` 有效，自动将当前主板运行系统备份一份到新卡 `/OS/01_<系统名>.bin`；③ 若插入的是已有固件的 FAT32 老卡，原样挂载读取，**绝不误格式化**。
7. **中文 UI 验收**：新增中文界面文本时，必须先将新增汉字加入 [gen_cn_font.py](gen_cn_font.py) 重新生成 `main/font_cn16.h`（或确认目标固件已内置对应中文字库）；编译通过不代表不缺字。
8. **Windows 批处理编码**：所有 `.bat` 脚本内容必须保持 **纯 ASCII**，中文交互菜单一律放到 Python 脚本中配合 `PYTHONUTF8=1` 输出，避免 Windows GBK 解析乱码。
9. **隐私与安全**：禁止提交或外发 Wi-Fi 密码、API Token、设备 MAC 身份备份文件（`Pocket-Backups/`）及未脱敏日志。

---

## 二之二、新固件必须遵守的产品与体验规范（强制）

所有基于本平台新开发或移植的独立系统固件，必须同时满足以下 4 项强制产品规范（详细实现模板见 [docs/os-porting-guide.md](docs/os-porting-guide.md)）：

1. **烧入新固件后自动重启并直接进入新固件页面**：
   - 通过多系统启动器切换或 USB 刷入/推送新固件完成后，必须自动切换启动分区到 `ota_0` 并执行 `esp_restart()`，直接进入新固件的主页面，不得停留在启动器或黑屏等待手动重启。
2. **内置「TF魔盒应用」页面（小游戏 / 实用应用 / 系统直切承载页）**：
   - **一级显眼入口（硬性必检，严禁隐藏）**：每个新固件必须在**一级主菜单 / 应用列表首屏（无需翻多页，严禁藏在二级设置或隐藏长按组合键里）**提供独立且显眼的 **「TF魔盒应用」** 图标/菜单项（1-bit SDMMC：`CLK=45, CMD=47, D0=21`，FAT32 `/sdcard`），用户开机进菜单一眼可见、点 OK 直达，用于浏览 TF 卡容量、`/APPS/`、`/GAMES/` 以及 `/OS/` 目录。
   - **固件内换新卡弹窗极速格式化（硬性必检）**：统一复用公共组件 [reference/tf_fast_format](reference/tf_fast_format/include/tf_fast_format.h)（`tf_sd_mount_checked` + `tf_fast_format_fat32` + `tf_backup_running_os_if_empty`）。在「TF魔盒应用」中尝试挂载 TF 卡时，若返回 `TF_MOUNT_BAD_FS`（卡已插入但为 exFAT / 未格式化 / GPT 等非 FAT32 格式），**必须弹出二级确认框（「检测到新卡(非FAT32)，是否格式化为 FAT32？」— 默认高亮取消防误格，选确认格式化后执行）**，严禁静默清空；用户确认后通过 32 KB 内部 DMA 突发极速格式化（64G 约 4 秒、128G 约 9 秒、256G 约 18 秒）并实时显示进度条，自动创建 `/OS`、`/OS/.nvs`、`/GAMES`、`/APPS` 并备份当前系统到新卡 `/OS/01_<name>.bin`（仅当 `/OS` 为空时），老 FAT32 卡绝不触发。
   - **点选固件直接切入启动协议**：固件须在 `sdkconfig.defaults` 开启 `CONFIG_FATFS_LFN_HEAP=y`（支持长文件名）；在「TF魔盒应用」中点选 `/sdcard/OS/<目标>.bin` 时，弹出二级确认菜单（**「确认进入新系统？」**，提供 **「确认进入 / 取消返回」**，支持旋钮和 A/B 切换选择、OK 确认）；用户选择确认进入后，向 `/sdcard/OS/AUTOBOOT.TXT` 写入该文件名并卸载 `/sdcard`，再向 Flash `0x00E6F000` 写入 4 字节 `"MBOO"` 并调用 `esp_restart()`；魔盒启动器开机读到 `AUTOBOOT.TXT` 会自动删除该文件、备份当前系统 NVS、恢复目标系统 NVS、刷写 `ota_0` 并直接重启进入选中固件。
   - **目录隔离与持久化存储红线（防丢资料必读）**：
     - 除写入 `/sdcard/OS/AUTOBOOT.TXT` 触发直切外，严禁修改或删除 `/sdcard/OS/` 下的任何固件与 `.nvs`/`.history`/`.favorites` 文件；
     - **NVS 独立存档按「去编号核心名」绑定**：魔盒启动器切系统时自动将 24 KB `nvs` 分区按去前缀核心名备份/恢复至 `/sdcard/OS/.nvs/<核心名>.nvs`（如 `01_PassportOS.bin`、`04_PassportOS.bin` 统一绑定 `PassportOS.nvs`），确保删除其他固件自动重排编号后**绝不丢失 Wi-Fi 与文本资料**；
     - **严禁依赖私有 Flash `storage` / `spiffs` 分区存用户资料**：16 MB 多系统分区表仅提供 `nvs (24 KB)`、`ota_0 (14 MB)`、`launcher (1.6 MB)`，**无 Flash SPIFFS `storage` 分区**！所有超过 NVS 容量的文件（头像、名片图片、录音、存档、大资源）**必须存到 TF 卡 `/sdcard/APPS/<系统名>/` 或 `/sdcard/GAMES/<game_id>/`**，否则掉电或跨系统切换后无法保存；
     - **文件名编码与统一展示名规范**：`/sdcard/OS/` 下 `.bin` 镜像文件名一律保持**纯 ASCII**（如 `01_PassportOS.bin`），避免不同固件 FATFS 编码不一致导致乱码或直切失效；魔盒启动器与各固件「TF魔盒应用」统一调用 `tf_format_os_display_name()` 渲染完全一致的中文展示名（`01 AI护照多宝箱`、`02 直播电视`、`03 工作工具箱`、`04 对讲机`，写入 `AUTOBOOT.TXT` 仍保留原 ASCII 文件名）；
     - **删除固件体验规范**：在魔盒启动器删除固件后必须自动重排编号并**停留在启动器列表页**，不得自动跳出进入系统；USB 协议同时支持 `MB_LIST <子目录>` 与 `MB_DEL <相对路径>`。
3. **电池电量与充电状态检测（强制标配）**：
   - 状态栏或系统页必须实时显示电池电量百分比与充电状态，严格使用 Badge-5 LCD v2 实测引脚（参考 [main/battery.c](main/battery.c)）：
     - `VBAT_ADC = GPIO 7`（`ADC1_CHANNEL_6`，12-bit，12 dB 衰减，Curve-Fitting 校准，1:1 分压 `Vbat = Vadc × 2 × 1016 / 1000` 实测分压补偿；**必须**跨时间分散采样 ≥ 32 点去极值均值 + EMA 低通滤波 + **实测带载锂电曲线（3.28V=0% ~ 4.16V=100%，对齐 4.178V 满电与 3.27V 关机）+ 放电单调防反弹 + `RTC_NOINIT_ATTR` 软重启继承**；无 Wi-Fi 轻载启动器查表时加 `-40 mV` 轻载补偿，确保与运行态固件电量对齐）。
     - `CHG_STAT = GPIO 42`（TP4056 `STDBY` 脚，低电平表示充满；注意本板未将 `VDDUSB` 或 `TP4056 CHRG` 接入主控 GPIO，未接电池或电压越界时显示 `USB`）。
     - **USB 插拔与充电检测防踩坑铁律**：
       - **严禁**使用 `usb_serial_jtag_is_connected()` 判断拔线（ESP32-S3 拔线后会锁死返回 `true`）；必须比对 `USB_SERIAL_JTAG.fram_num.sof_frame_index` 在 ≥ 5 ms 窗口前后是否递增（插电脑 USB 每秒 +1000，拔线瞬间冻结），拔线后立即重置电压低点基准。
       - 充电态统一按三条件组合判定：`GPIO 42 == 0`（已充满）|| `USB SOF 帧递增`（插电脑）|| `滤波电压相对运行低点抬升 ≥ 60 mV`（插纯手机充电头，电量 < 85% 时触发）；**严禁**用静态电压阈值（如 `>= 4.14 V`）判断充电，防止满电拔线后闪电图标不灭。
     - **手机式充电动画效果（强制标配）**：充电时状态栏电池图标必须呈现类似手机的**绿色动态流动填充条 + 闪电图标（⚡）**，充满后定格为满格绿色 + 闪电 + `100%`，拔线后 2 秒内灭闪电切回普通电量条，电量 `≤ 20%` 时切换红色低电警示。
4. **超长待机 & 快捷返回魔盒启动器（强制标配）**：
   - **全机按键与旋钮方向框死铁律（严禁改反）**：
     - **A 键（`GPIO 1`）**：单击 = **向上翻（UP）**；长按 `1.5~2 秒` = 进入零射频超长待机（无重启瞬时唤醒）；
     - **B 键（`GPIO 48`）**：单击 = **向下翻（DOWN）**；长按 `≥ 5 秒` = 提示 1 秒后写 `"MBOO"` 自动重启进魔盒启动器；
     - **旋钮（`ENC_A=38, ENC_B=40`）**：菜单/翻页时 **顺时针 = 向下翻（DOWN）**、**逆时针 = 向上翻（UP）**；涉及**音量调节**时 **顺时针 = 音量减小（-）**、**逆时针 = 音量增加（+）**。
   - **长按 A 键（`GPIO 1`，1.5~2 秒）→ 主动进入超长待机**：
     - **平时保持正常状态，严禁自动进入超长待机**；仅当用户主动长按 A 键 `1.5~2 秒` 时才触发进入超长待机（避免日常使用或挂机时意外断网休眠）。
     - **零射频省电动作**：依次停止并反初始化 Wi-Fi（`esp_wifi_disconnect` → `esp_wifi_stop` → `esp_wifi_deinit`）与蓝牙/BLE（`esp_bt_controller_disable` / `nimble_port_stop`）；关闭背光 `GPIO 14 = 0` + ST7789 `DISPOFF (0x28)` & `SLPIN (0x10)` + 功放 `GPIO 3 = 0` + 震动 `GPIO 4 = 0` + ES8311/I2S + 卸载 TF 卡与 SDMMC + 停止 ADC/定时器；**等待 A 键松手后再武装唤醒**。
     - **全按键任意唤醒实现（硬件约束必读）**：因 Badge-5 LCD v2 的 `BTN_OK (GPIO 39)` 与 `BTN_B (GPIO 48)` 不在 ESP32-S3 RTC GPIO（`0~21`）范围内、无法触发 Deep Sleep `EXT0/EXT1`，统一采用 **全断网零射频深度 Light Sleep**：通过 `gpio_wakeup_enable()` 将 `GPIO 1 (A)`、`GPIO 39 (OK)`、`GPIO 48 (B)` 全部配置为 `GPIO_INTR_LOW_LEVEL` 唤醒源并调用 `esp_sleep_enable_gpio_wakeup()` 后进入 `esp_light_sleep_start()`（静态电流约 0.24 mA）。**无重启瞬时唤醒铁律**：`esp_light_sleep_start()` 唤醒后**严禁调用 `esp_restart()`**（会导致开机重启感），必须直接关闭唤醒中断、等按键松手并恢复 `SLPOUT/DISPON`、背光和 Wi-Fi，毫秒级无缝回到休眠前的原页面。
   - **长按 B 键（`GPIO 48`，超过 5 秒）→ 提示 1 秒后直接自动重启进入魔盒启动器**：
     - 任意运行中的系统固件必须监听 B 键（`GPIO 48`）持续按下 ≥ 5 秒（建议按住 2 秒起在屏幕顶部或弹窗提示「继续按住将返回魔盒启动器」）；
     - 达到 5 秒后，屏幕提示 **「正在返回魔盒启动器...」** 停留 1 秒，向 Flash 地址 `0x00E6F000` 写入 4 字节一次性魔数 `"MBOO"`（`esp_flash_erase_region(NULL, 0x00E6F000, 4096)` + `esp_flash_write(NULL, "MBOO", 0x00E6F000, 4)`），随后调用 `esp_restart()`，Bootloader 会自动识别并擦除该标志，**免按键直接重启进入魔盒启动器**。
5. **统一双二维码 Wi-Fi 配网规范（凡涉及联网固件必用）**：
   - 任何需要 Wi-Fi 配网的新固件，统一复用仓库内置的双二维码配网组件 [reference/WiFi-Portal-Kit](reference/WiFi-Portal-Kit/接入说明.md)（`components/wifi_portal`，自带 240×320 RGB565 二维码绘制与 `192.168.4.1` 强制门户，手机先扫码连热点、再扫码输入家庭 Wi-Fi 密码）。
   - 配网凭据统一保存在默认 NVS `wifi_portal/station_v1`，通过 `wifi_portal_connect(false, wifi_portal_draw_240x320, &screen)` 接入（任务栈 ≥ 6 KiB，开机自动优先重连，失败自动弹配网二维码，并支持在设置页传 `force_setup=true` 触发重新配网）。
6. **大型游戏 / 大资源分离规范（支持 50 MB ~ 数 GB 游戏）**：
   - **代码与资源彻底分离**：游戏引擎/逻辑编译为 `.bin`（≤ 14 MB，建议 ≤ 4 MB 以便秒切系统）；**禁止**把大图片、动画、BGM、配音、全量字库编进 Flash。所有大资源统一放 TF 卡 `/sdcard/GAMES/<game_id>/`（含 `manifest.json`、`sprites/`、`maps/`、`audio/`、`fonts/`、`saves/`），严禁触碰 `/sdcard/OS/`。
   - **8 MB PSRAM 按场景流式加载**：严禁一次性加载全部资源；按关卡/场景用 `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` 加载（安全占用 ≤ 6.5 MB），切关先释放上一关内存；长音频/BGM 从 TF 卡环形缓冲流式播放；大量小图打成 `.pak` 单包减少 `fopen` 卡顿；缺资源包时给出中文提示不得崩溃。
7. **ESP32-S3 双核 Xtensa 任务栈与 8 MB PSRAM 卸载规范（移植 C3 固件必检）**：
   - **任务栈余量**：双核 Xtensa ESP32-S3 的寄存器窗口保存帧显著大于单核 RISC-V ESP32-C3，严禁沿用 C3 的极限小栈：`CONFIG_FREERTOS_IDLE_TASK_STACKSIZE` 必须 **≥ 2048 B**，`CONFIG_ESP_MAIN_TASK_STACK_SIZE` **≥ 8192~16384 B**，常驻按键/串口/心跳/音频等业务任务栈 **≥ 4096 B**，含 LVGL/网络/日志打印的调度任务 **≥ 8192~12288 B**，防止开机或按键交互时触发栈溢出重启。
   - **8 MB Octal PSRAM 卸载（防「内存不足」铁律）**：本机配有 8 MB Octal PSRAM，但 FreeRTOS 任务栈（如 `xTaskCreate` 申请 16~32 KB 语音/AI 任务栈）默认从内部 SRAM 分配。凡同时启用 Wi-Fi + BLE/TLS/LVGL/语音编解码的固件，**必须**在 `sdkconfig.defaults` 开启：`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048`、`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`、`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`、`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`（启用 BLE 时），并将非 DMA 的 LVGL 内存池、帧缓存和音频软缓冲改为 `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`（绝不能照搬 C3 代码把几十 KB 缓冲强绑 `MALLOC_CAP_INTERNAL`），避免 8 MB PSRAM 闲置而内部 SRAM 碎片化导致「内存不足」。**注意例外**：ESP32-S3 SDMMC 外设无法直接从 PSRAM 做 DMA，TF 卡读写/格式化缓冲须使用内部 DMA 内存（`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`）或 `CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n`，避免退化为 512 字节单扇区读写导致卡顿。

---

## 三、按任务加载上下文路由表

| 任务类型 | 修改前必读文件 |
| --- | --- |
| 新开智能体开发新玩法（可直接复制提示词） | [docs/agent-prompt.md](docs/agent-prompt.md) |
| 硬件引脚、屏幕、音频、TF 卡、按键 | [docs/hardware-spec.md](docs/hardware-spec.md)、[main/board_pins.h](main/board_pins.h) |
| 移植新开源固件到 TF 卡 `/OS/` | [docs/os-porting-guide.md](docs/os-porting-guide.md)、[docs/hardware-spec.md](docs/hardware-spec.md) |
| 新固件接入 Wi-Fi 配网（双二维码） | [reference/WiFi-Portal-Kit/接入说明.md](reference/WiFi-Portal-Kit/接入说明.md)、[reference/WiFi-Portal-Kit/components/wifi_portal/include/wifi_portal.h](reference/WiFi-Portal-Kit/components/wifi_portal/include/wifi_portal.h) |
| 固件内 TF 新卡弹窗极速转 FAT32 | [reference/tf_fast_format/include/tf_fast_format.h](reference/tf_fast_format/include/tf_fast_format.h)、[reference/tf_fast_format/tf_fast_format.c](reference/tf_fast_format/tf_fast_format.c) |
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
- **仅重编并更新启动器 / Bootloader**：在已激活 ESP-IDF 环境中执行 `idf.py app` / `idf.py bootloader`。

### 换电脑迁移清单
只需把整个 `pocket-multiboot` 文件夹拷到 U 盘、网盘或推送到你的私有 Git 仓库：
- **只用来批量烧录新机 / USB 传系统**：新电脑无需装 ESP-IDF，装好 Python 3 后直接双击 `批量烧录新机.bat` 即可自动补齐 `esptool`/`pyserial` 并开始烧录。
- **还要继续移植编译新固件**：新电脑装好 ESP-IDF 5.5 后，打开本目录并让 AI 智能体读取 `AGENTS.md` 即可无缝续接。

---

## 五、必须执行的验证与交付格式

- **不得把编译通过描述为真机验证通过**。每次完成固件开发或移植，必须核对：
  1. 目标架构为 `esp32s3`；
  2. 生成的 `.bin` 大小 **≤ 14 MB**；
  3. 若涉及烧录或 USB 推送，**无需再让用户手动按住 B 键**（`push_os_usb.py` 已内置免按键自动进入魔盒启动器 + 推送 + 自动重启直进新系统）。
- 最终交付汇报格式：

```text
Build: PASS / FAIL / NOT RUN
Binary Size: <实际大小> / 14.00 MB (ota_0)
Device / USB Push: PASS / FAIL / NOT RUN
Unverified: 仍需真机上电、音频、按键或网络确认的事项
```
