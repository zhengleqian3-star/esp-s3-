#include "board_pins.h"
#include "display.h"
#include "input.h"
#include "sdcard.h"
#include "flasher.h"
#include "usb_sync.h"
#include "battery.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"

static const char *TAG = "toy_os";

static os_entry_t s_os_list[MAX_OS_ITEMS];
static int s_os_count = 0;
static char s_fav_list[MAX_OS_ITEMS][MAX_OS_NAME];
static int s_fav_count = 0;
static char s_active_os[MAX_OS_NAME] = {0};

static uint64_t s_sd_used = 0;
static uint64_t s_sd_free = 0;
static uint64_t s_sd_total = 0;
static bool s_sd_space_ok = false;

static battery_info_t s_bat = {0};
static int s_chg_anim = 0;

static volatile bool s_need_reload = false;
static bool s_format_failed_once = false;
static volatile bool s_usb_prog_dirty = false;
static volatile int s_usb_prog_pct = 0;
static char s_usb_prog_stage[64] = {0};
static char s_prog_title[64] = {0};

static void on_usb_reload(void) {
    s_need_reload = true;
}

static void on_usb_progress(const char *stage, int percent) {
    if (stage) {
        snprintf(s_usb_prog_stage, sizeof(s_usb_prog_stage), "%.63s", stage);
    }
    s_usb_prog_pct = percent;
    s_usb_prog_dirty = true;
}

static bool is_os_fav(const char *name) {
    if (!name || !name[0]) return false;
    for (int i = 0; i < s_fav_count; i++) {
        if (strcasecmp(s_fav_list[i], name) == 0) return true;
    }
    return false;
}

static int total_menu_items(void) {
    // OS items + "常用魔盒" + "+ 安装新玩法" + "安装历史" + "本机信息"
    return sd_is_mounted() ? (s_os_count + 4) : 1;
}

static void format_bytes(uint64_t bytes, char *out, size_t len) {
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        snprintf(out, len, "%.1fGB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        snprintf(out, len, "%.1fMB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, len, "%lluKB", (unsigned long long)(bytes / 1024ULL));
    }
}

static void format_size(uint32_t bytes, char *out, size_t len) {
    if (bytes >= 1024 * 1024) {
        snprintf(out, len, "%.2fMB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, len, "%luKB", (unsigned long)(bytes / 1024));
    }
}

// Retro-Tech Header (y = 20..50, bezel-safe)
static void draw_header(const char *title) {
    // Acid-lime "TOY" cartridge badge on left
    disp_fill_rect(8, 22, 34, 22, COL_LIME);
    disp_draw_rect2(8, 22, 34, 22, COL_INK);
    disp_draw_text(13, 29, "TOY", COL_INK, 1, 1);

    // Main title
    disp_draw_utf8(46, 25, title, COL_INK, 120);

    // Smartphone-style battery pill on right (x = 164..228, y = 22..44, w = 64, h = 22)
    const int bx = 164, by = 22, bw = 64, bh = 22;
    disp_fill_rect(bx, by, bw, bh, COL_CARD_BG);
    disp_draw_rect2(bx, by, bw, bh, COL_INK);
    // Battery terminal nub on right
    disp_fill_rect(bx + bw, by + 6, 4, 10, COL_INK);

    if (s_bat.valid) {
        int inner_w = bw - 4;
        int inner_h = bh - 4;
        int fill_pct = s_bat.percent;
        uint16_t fill_col = COL_YELLOW_PILL;

        if (s_bat.is_full) {
            fill_pct = 100;
            fill_col = COL_LIME;
        } else if (s_bat.charging) {
            // Animated flowing charge bar (like smartphone charging status!)
            int base = (s_bat.percent / 20) * 20;
            if (base > 80) base = 60;
            int step = (s_chg_anim % 4); // 0..3
            fill_pct = base + step * 15;
            if (fill_pct > 100) fill_pct = 100;
            if (fill_pct < 20) fill_pct = 20;
            fill_col = COL_LIME;
        } else if (s_bat.percent <= 20) {
            fill_col = COL_RED_ALERT;
        }

        int fw = (inner_w * fill_pct) / 100;
        if (fw > 0) {
            disp_fill_rect(bx + 2, by + 2, fw, inner_h, fill_col);
        }

        char bat_txt[16];
        snprintf(bat_txt, sizeof(bat_txt), "%d%%", s_bat.percent);
        if (s_bat.charging) {
            // Lightning bolt + percentage
            disp_draw_lightning(bx + 5, by + 5, COL_INK);
            disp_draw_text(bx + 15, by + 7, bat_txt, COL_INK, 1, 1);
        } else {
            int tx = bx + (bw - (int)strlen(bat_txt) * 8) / 2;
            uint16_t fg = (s_bat.percent <= 20 && fw > bw / 2) ? COL_WHITE_TXT : COL_INK;
            disp_draw_text(tx, by + 7, bat_txt, fg, 1, 1);
        }
    } else {
        disp_fill_rect(bx + 2, by + 2, bw - 4, bh - 4, COL_YELLOW_PILL);
        disp_draw_lightning(bx + 7, by + 5, COL_INK);
        disp_draw_text(bx + 18, by + 7, "USB", COL_INK, 1, 1);
    }

    // Crisp 2px divider rule under header
    disp_fill_rect(8, 48, LCD_H_RES - 16, 2, COL_INK);
}

// Retro Dark-Slate Footer Pill (y = 272..294, bezel-safe)
static void draw_footer(const char *hint) {
    disp_fill_rect(8, 271, LCD_H_RES - 16, 23, COL_DARK_BAR);
    disp_draw_rect2(8, 271, LCD_H_RES - 16, 23, COL_INK);
    disp_draw_utf8(16, 274, hint, COL_WHITE_TXT, LCD_H_RES - 32);
}

// Storage & Device Memory Strip (y = 52..97)
static void draw_storage_bar(void) {
    disp_draw_card(8, 52, LCD_H_RES - 16, 45, COL_CARD_BG, false);

    if (sd_is_mounted() && s_sd_space_ok && s_sd_total > 0) {
        char u_str[16], f_str[16], line[48];
        format_bytes(s_sd_used, u_str, sizeof(u_str));
        format_bytes(s_sd_free, f_str, sizeof(f_str));
        snprintf(line, sizeof(line), "占用%s 剩余%s", u_str, f_str);
        disp_draw_utf8(14, 55, line, COL_INK, LCD_H_RES - 28);

        int pct = (int)((s_sd_used * 100ULL) / s_sd_total);
        if (pct == 0 && s_sd_used > 0) pct = 2;
        if (pct > 100) pct = 100;

        // 6px lime storage progress bar with border
        disp_fill_rect(14, 72, LCD_H_RES - 28, 6, COL_CREAM);
        disp_draw_rect(14, 72, LCD_H_RES - 28, 6, COL_INK);
        int fill_w = ((LCD_H_RES - 32) * pct) / 100;
        if (fill_w > 0) {
            disp_fill_rect(16, 74, fill_w, 2, COL_LIME);
        }
    } else if (!sd_is_mounted()) {
        const char *st = (sd_get_status() == SD_STATUS_BAD_FS) ? "内存卡格式不支持" : "未检测到内存卡";
        disp_draw_utf8(14, 56, st, COL_RED_ALERT, LCD_H_RES - 28);
    }

    // Device memory row (Flash + live free RAM)
    uint32_t free_total_kb = (uint32_t)((esp_get_free_heap_size() +
                                         heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) / 1024);
    char mem_line[48];
    snprintf(mem_line, sizeof(mem_line), "本机内存 16M  剩%.1fM", free_total_kb / 1024.0);
    disp_draw_utf8(14, 80, mem_line, COL_MUTED_INK, LCD_H_RES - 28);
}

static void format_os_display_name(const char *filename, char *out, size_t out_len) {
    if (!filename || !out || out_len == 0) return;
    char base[MAX_OS_NAME];
    snprintf(base, sizeof(base), "%s", filename);
    size_t nlen = strlen(base);
    if (nlen > 4 && strcasecmp(base + nlen - 4, ".bin") == 0) {
        base[nlen - 4] = '\0';
    }
    char prefix[8] = {0};
    const char *core = base;
    if (base[0] >= '0' && base[0] <= '9' &&
        base[1] >= '0' && base[1] <= '9' &&
        base[2] == '_') {
        snprintf(prefix, sizeof(prefix), "%c%c ", base[0], base[1]);
        core = base + 3;
    }
    const char *cn = NULL;
    if (strcasecmp(core, "PassportOS") == 0 || strcasecmp(core, "passport-os") == 0) {
        cn = "AI护照多宝箱";
    } else if (strcasecmp(core, "BadgeTV") == 0) {
        cn = "直播电视";
    } else if (strcasecmp(core, "PassportAIO") == 0 || strcasecmp(core, "AIPassport") == 0 ||
               strcasecmp(core, "passport_device") == 0) {
        cn = "工作工具箱";
    } else if (strcasecmp(core, "BuddyRadar") == 0 || strcasecmp(core, "buddyrradar") == 0 ||
               strcasecmp(core, "nearby_s3") == 0) {
        cn = "对讲机";
    } else if (strcasecmp(core, "XiaoZhi") == 0 || strcasecmp(core, "xiaozhi-custom") == 0 ||
               strcasecmp(core, "ai-passport-xiaozhi-custom") == 0 ||
               strcasecmp(core, "trae_card") == 0) {
        cn = "小智AI对话机器人";
    } else if (strcasecmp(core, "GyroTank") == 0 || strcasecmp(core, "gyro-tank") == 0 ||
               strcasecmp(core, "orbit-guard") == 0) {
        cn = "陀螺坦克";
    } else if (strcasecmp(core, "SkiWhiteout") == 0 || strcasecmp(core, "ski-whiteout") == 0) {
        cn = "极限滑雪大冒险";
    } else if (strcasecmp(core, "DeliveryWife") == 0 || strcasecmp(core, "BaoliMotuo") == 0 ||
               strcasecmp(core, "volt_run") == 0) {
        cn = "靠送外卖养娇妻";
    } else if (strcasecmp(core, "ShanHai") == 0 || strcasecmp(core, "shanhai-shiling") == 0 ||
               strcasecmp(core, "ShanHaiShiLing") == 0) {
        cn = "山海噬灵";
    } else if (strcasecmp(core, "Ride318") == 0 || strcasecmp(core, "ride-318") == 0 ||
               strcasecmp(core, "ride318-badge5") == 0) {
        cn = "318模拟器";
    } else if (strcasecmp(core, "PocketBox") == 0 || strcasecmp(core, "pocket-box") == 0 ||
               strcasecmp(core, "pocketbox-badge5") == 0) {
        cn = "口袋百宝袋";
    } else if (strcasecmp(core, "AiPager") == 0 || strcasecmp(core, "ai-pager") == 0 ||
               strcasecmp(core, "aipager-badge5") == 0) {
        cn = "随身BB机";
    }
    if (cn) {
        snprintf(out, out_len, "%.6s%s", prefix, cn);
    } else if (prefix[0]) {
        snprintf(out, out_len, "%.6s%.80s", prefix, core);
    } else {
        snprintf(out, out_len, "%.88s", base);
    }
}

static void render_menu(int sel, int scroll) {
    disp_clear_grid();
    draw_header("魔盒启动器");
    draw_storage_bar();

    if (!sd_is_mounted()) {
        bool bad_fs = (sd_get_status() == SD_STATUS_BAD_FS);
        disp_draw_card(8, 102, LCD_H_RES - 16, 110, COL_CARD_BG, true);
        disp_fill_rect(10, 104, 6, 106, bad_fs ? COL_YELLOW_PILL : COL_RED_ALERT);

        if (bad_fs) {
            disp_draw_utf8(22, 112, "内存卡格式不支持", COL_RED_ALERT, LCD_H_RES - 36);
            disp_draw_utf8(22, 134, "请格式化为 FAT32 格式", COL_INK, LCD_H_RES - 36);
            disp_draw_utf8(22, 156, "将固件 .bin 放入 /OS/ 目录", COL_MUTED_INK, LCD_H_RES - 36);
            disp_draw_utf8(22, 180, "按 B 键重新检测", COL_INK, LCD_H_RES - 36);
        } else {
            disp_draw_utf8(22, 112, "未检测到内存卡", COL_RED_ALERT, LCD_H_RES - 36);
            disp_draw_utf8(22, 134, "请插入 FAT32 格式内存卡", COL_INK, LCD_H_RES - 36);
            disp_draw_utf8(22, 156, "将固件 .bin 放入 /OS/ 目录", COL_MUTED_INK, LCD_H_RES - 36);
            disp_draw_utf8(22, 180, "插卡后按 B 键刷新", COL_INK, LCD_H_RES - 36);
        }

        disp_draw_card(8, 222, LCD_H_RES - 16, 40, COL_LIME, true);
        disp_draw_utf8(20, 234, "> 启动当前系统", COL_INK, LCD_H_RES - 40);

        draw_footer("OK启动  B刷新");
        disp_flush();
        return;
    }

    const int list_y = 102;
    const int row_h = 38;
    const int row_gap = 4;
    const int visible_rows = 4;
    int total = total_menu_items();

    int card_w = (total > visible_rows) ? (LCD_H_RES - 22) : (LCD_H_RES - 16);

    for (int i = 0; i < visible_rows && (scroll + i) < total; i++) {
        int idx = scroll + i;
        int y = list_y + i * (row_h + row_gap);
        bool is_sel = (idx == sel);

        disp_draw_card(8, y, card_w, row_h, is_sel ? COL_LIME : COL_CARD_BG, true);
        // Left cartridge spine accent
        disp_fill_rect(10, y + 2, 5, row_h - 4, is_sel ? COL_INK : COL_DARK_BAR);

        if (idx < s_os_count) {
            bool is_active = (s_active_os[0] && strcasecmp(s_os_list[idx].name, s_active_os) == 0);
            bool is_fav = is_os_fav(s_os_list[idx].name);
            char sz[20];
            format_size(s_os_list[idx].size_bytes, sz, sizeof(sz));

            char disp_name[MAX_OS_NAME];
            format_os_display_name(s_os_list[idx].name, disp_name, sizeof(disp_name));

            disp_draw_utf8(20, y + 4, disp_name, COL_INK, card_w - (is_fav ? 50 : 36));
            disp_draw_text(20, y + 24, sz, is_sel ? COL_INK : COL_MUTED_INK, 1, 1);

            if (is_fav) {
                disp_draw_utf8(8 + card_w - (is_active ? 38 : 24), y + 11, "★", COL_INK, 18);
            }
            if (is_active) {
                // Bright green active OS dot on right
                disp_draw_dot(8 + card_w - 14, y + row_h / 2, 5, COL_ACTIVE_DOT, COL_INK);
            } else if (is_sel && !is_fav) {
                // Small selection indicator block
                disp_fill_rect(8 + card_w - 14, y + row_h / 2 - 3, 6, 6, COL_INK);
            }
        } else if (idx == s_os_count) {
            // ★ 常用魔盒
            disp_fill_rect(10, y + 2, 5, row_h - 4, is_sel ? COL_INK : COL_YELLOW_PILL);
            char fav_lbl[32];
            snprintf(fav_lbl, sizeof(fav_lbl), "★ 常用魔盒 (%d)", s_fav_count);
            disp_draw_utf8(20, y + 11, fav_lbl, COL_INK, card_w - 28);
        } else if (idx == s_os_count + 1) {
            // + 安装新玩法
            disp_fill_rect(10, y + 2, 5, row_h - 4, is_sel ? COL_INK : COL_LIME_DARK);
            disp_draw_utf8(20, y + 11, "+ 安装新玩法", COL_INK, card_w - 28);
        } else if (idx == s_os_count + 2) {
            // 安装历史
            disp_fill_rect(10, y + 2, 5, row_h - 4, is_sel ? COL_INK : COL_DARK_BAR);
            disp_draw_utf8(20, y + 11, "安装历史", COL_INK, card_w - 28);
        } else {
            // 本机信息
            disp_fill_rect(10, y + 2, 5, row_h - 4, is_sel ? COL_INK : COL_MUTED_INK);
            disp_draw_utf8(20, y + 11, "本机信息", COL_INK, card_w - 28);
        }
    }

    // Minimalist scrollbar on right edge if more than 4 items
    if (total > visible_rows) {
        int track_y = list_y;
        int track_h = visible_rows * row_h + (visible_rows - 1) * row_gap;
        disp_fill_rect(LCD_H_RES - 9, track_y, 3, track_h, COL_SHADOW);
        int thumb_h = (track_h * visible_rows) / total;
        if (thumb_h < 18) thumb_h = 18;
        int max_scroll = total - visible_rows;
        int thumb_y = track_y + ((track_h - thumb_h) * scroll) / (max_scroll > 0 ? max_scroll : 1);
        disp_fill_rect(LCD_H_RES - 10, thumb_y, 5, thumb_h, COL_INK);
    }

    draw_footer("OK启动 长按收藏/删除");
    disp_flush();
}

static bool confirm_dialog(const char *title, const char *line1, const char *line2, bool danger) {
    bool pick_yes = !danger; // default to Cancel for destructive delete!
    while (1) {
        disp_clear_grid();
        draw_header("确认操作");

        disp_draw_card(8, 62, LCD_H_RES - 16, 186, COL_CARD_BG, true);
        disp_fill_rect(10, 64, LCD_H_RES - 20, 26, danger ? COL_RED_ALERT : COL_DARK_BAR);
        disp_draw_utf8(18, 69, title, COL_WHITE_TXT, LCD_H_RES - 36);

        disp_draw_utf8(18, 104, line1, COL_INK, LCD_H_RES - 36);
        disp_draw_utf8(18, 130, line2, COL_MUTED_INK, LCD_H_RES - 36);

        // Yes button
        uint16_t yes_bg = pick_yes ? (danger ? COL_RED_ALERT : COL_LIME) : COL_CREAM;
        disp_draw_card(18, 184, 94, 42, yes_bg, pick_yes);
        disp_draw_utf8(46, 197, "确认", (pick_yes && danger) ? COL_WHITE_TXT : COL_INK, 80);

        // No button
        uint16_t no_bg = !pick_yes ? COL_YELLOW_PILL : COL_CREAM;
        disp_draw_card(128, 184, 94, 42, no_bg, !pick_yes);
        disp_draw_utf8(156, 197, "取消", COL_INK, 80);

        draw_footer("旋钮选择  按压确认  A取消");
        disp_flush();

        while (1) {
            input_event_t ev = input_poll(100);
            if (ev == INPUT_UP || ev == INPUT_DOWN) {
                pick_yes = !pick_yes;
                break;
            }
            if (ev == INPUT_OK) return pick_yes;
            if (ev == INPUT_BACK) return false;
        }
    }
}

static void on_flash_progress(const char *stage, int percent) {
    disp_clear_grid();
    draw_header(s_prog_title[0] ? s_prog_title : "魔盒启动器");

    disp_draw_card(8, 72, LCD_H_RES - 16, 162, COL_CARD_BG, true);
    disp_draw_utf8(18, 92, stage, COL_INK, LCD_H_RES - 36);
    disp_draw_progress(18, 126, LCD_H_RES - 36, 28, percent, COL_LIME);

    char pct_str[16];
    snprintf(pct_str, sizeof(pct_str), "%d%%", percent);
    int tx = (LCD_H_RES - (int)strlen(pct_str) * 16) / 2;
    disp_draw_text(tx, 174, pct_str, COL_INK, 2, 2);

    draw_footer("请勿断电或拔卡！");
    disp_flush();
}

static void show_message(const char *title, const char *msg, uint16_t accent_col) {
    disp_clear_grid();
    draw_header(title);
    disp_draw_card(8, 76, LCD_H_RES - 16, 148, COL_CARD_BG, true);
    disp_fill_rect(10, 78, LCD_H_RES - 20, 8, accent_col);
    disp_draw_utf8(18, 108, msg, COL_INK, LCD_H_RES - 36);
    disp_draw_utf8(18, 162, "按任意键返回...", COL_MUTED_INK, LCD_H_RES - 36);
    draw_footer("按 确认 / A / B 继续");
    disp_flush();

    while (1) {
        input_event_t ev = input_poll(100);
        if (ev == INPUT_OK || ev == INPUT_OK_LONG || ev == INPUT_BACK || ev == INPUT_ALT) break;
    }
}

static void backup_current_os_to_fresh_card(void) {
    char out_name[64] = "01_CurrentOS.bin";
    const esp_partition_t *ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    if (ota0) {
        esp_app_desc_t desc;
        if (esp_ota_get_partition_description(ota0, &desc) == ESP_OK && desc.project_name[0]) {
            char clean[32];
            int k = 0;
            for (int i = 0; desc.project_name[i] && k < 24; i++) {
                char c = desc.project_name[i];
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_') {
                    clean[k++] = c;
                }
            }
            clean[k] = '\0';
            if (clean[0]) {
                snprintf(out_name, sizeof(out_name), "01_%s.bin", clean);
            }
        }
    }
    snprintf(s_prog_title, sizeof(s_prog_title), "正在备份系统");
    char err_msg[96] = {0};
    if (flasher_backup_current_os(out_name, on_flash_progress, err_msg, sizeof(err_msg)) == ESP_OK) {
        sd_write_active_os(out_name);
        disp_clear_grid();
        draw_header("格式化成功");
        disp_draw_card(8, 76, LCD_H_RES - 16, 120, COL_CARD_BG, true);
        disp_fill_rect(10, 78, 6, 116, COL_LIME);
        disp_draw_utf8(24, 96, "已自动转换为 FAT32", COL_INK, LCD_H_RES - 40);
        disp_draw_utf8(24, 126, "已自动备份当前系统到新卡", COL_MUTED_INK, LCD_H_RES - 40);
        disp_draw_utf8(24, 156, out_name, COL_INK, LCD_H_RES - 40);
        disp_flush();
        vTaskDelay(pdMS_TO_TICKS(1200));
    }
}

static void reload_sd(bool force_remount) {
    bool just_formatted = false;
    if (force_remount || !sd_is_mounted()) {
        sd_unmount();
        sd_mount();
        if (sd_get_status() == SD_STATUS_NO_CARD) {
            s_format_failed_once = false;
        }
        // Auto-format new / exFAT / unformatted TF card to FAT32 automatically!
        if (!sd_is_mounted() && sd_get_status() == SD_STATUS_BAD_FS && !s_format_failed_once) {
            snprintf(s_prog_title, sizeof(s_prog_title), "自动格式化新卡");
            on_flash_progress("正在准备格式化 FAT32...", 2);
            if (sd_format_fat32(on_flash_progress) == ESP_OK) {
                just_formatted = true;
                s_format_failed_once = false;
                on_flash_progress("已自动转换为 FAT32", 100);
                vTaskDelay(pdMS_TO_TICKS(500));
            } else {
                s_format_failed_once = true;
                show_message("格式化失败", "请检查内存卡后按B键重试", COL_RED_ALERT);
            }
        }
    }
    if (sd_is_mounted()) {
        s_os_count = sd_scan_os_list(s_os_list, MAX_OS_ITEMS);
        if (just_formatted && s_os_count == 0) {
            backup_current_os_to_fresh_card();
            s_os_count = sd_scan_os_list(s_os_list, MAX_OS_ITEMS);
        }
        s_fav_count = sd_fav_load(s_fav_list, MAX_OS_ITEMS);
        sd_read_active_os(s_active_os, sizeof(s_active_os));
        s_sd_space_ok = sd_get_space_info(&s_sd_used, &s_sd_free, &s_sd_total);
    } else {
        s_os_count = 0;
        s_fav_count = 0;
        s_active_os[0] = '\0';
        s_sd_space_ok = false;
    }
}

// Long-press OS management dialog: 0=cancel, 1=toggle favorite, 2=delete
static int os_manage_dialog(const char *os_name, bool is_fav) {
    int choice = 0;
    const char *labels[3] = {
        is_fav ? "移出常用魔盒" : "加入常用魔盒",
        "删除此系统镜像",
        "返回列表"
    };

    while (1) {
        disp_clear_grid();
        draw_header("操作菜单");

        disp_draw_card(8, 56, LCD_H_RES - 16, 32, COL_DARK_BAR, false);
        char os_disp[MAX_OS_NAME];
        format_os_display_name(os_name, os_disp, sizeof(os_disp));
        disp_draw_utf8(16, 64, os_disp, COL_WHITE_TXT, LCD_H_RES - 32);

        for (int i = 0; i < 3; i++) {
            int y = 98 + i * 52;
            bool is_sel = (i == choice);
            uint16_t fill = COL_CARD_BG;
            uint16_t fg = COL_INK;
            if (is_sel) {
                fill = (i == 1) ? COL_RED_ALERT : (i == 0 ? COL_YELLOW_PILL : COL_LIME);
                fg = (i == 1) ? COL_WHITE_TXT : COL_INK;
            }
            disp_draw_card(8, y, LCD_H_RES - 16, 44, fill, true);
            disp_draw_utf8(22, y + 14, labels[i], fg, LCD_H_RES - 44);
        }

        draw_footer("旋钮选择  按压确认  A返回");
        disp_flush();

        while (1) {
            input_event_t ev = input_poll(100);
            if (ev == INPUT_UP) {
                choice = (choice > 0) ? (choice - 1) : 2;
                break;
            }
            if (ev == INPUT_DOWN) {
                choice = (choice + 1) % 3;
                break;
            }
            if (ev == INPUT_BACK) return 0;
            if (ev == INPUT_OK) {
                if (choice == 0) return 1;
                if (choice == 1) return 2;
                return 0;
            }
        }
    }
}

static void do_switch_os(const char *os_name, uint32_t size_bytes);

// Screen: ★ 常用魔盒
static void screen_favorites(void) {
    int sel = 0;
    int scroll = 0;
    const int vis = 4;

    while (1) {
        // Build list of favorited OS entries that currently exist
        int fav_idx[MAX_OS_ITEMS];
        int count = 0;
        for (int i = 0; i < s_fav_count; i++) {
            for (int j = 0; j < s_os_count; j++) {
                if (strcasecmp(s_fav_list[i], s_os_list[j].name) == 0) {
                    fav_idx[count++] = j;
                    break;
                }
            }
        }
        if (sel >= count) sel = (count > 0) ? (count - 1) : 0;
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + vis) scroll = sel - vis + 1;

        disp_clear_grid();
        draw_header("常用魔盒");

        if (count == 0) {
            disp_draw_card(8, 76, LCD_H_RES - 16, 120, COL_CARD_BG, true);
            disp_fill_rect(10, 78, LCD_H_RES - 20, 8, COL_YELLOW_PILL);
            disp_draw_utf8(24, 108, "常用魔盒为空", COL_INK, LCD_H_RES - 48);
            disp_draw_utf8(24, 140, "主页长按OK加入常用", COL_MUTED_INK, LCD_H_RES - 48);
            draw_footer("A返回");
            disp_flush();
        } else {
            for (int i = 0; i < vis && (scroll + i) < count; i++) {
                int k = fav_idx[scroll + i];
                int y = 60 + i * 50;
                bool is_sel = ((scroll + i) == sel);
                bool is_active = (s_active_os[0] && strcasecmp(s_os_list[k].name, s_active_os) == 0);

                disp_draw_card(8, y, LCD_H_RES - 16, 44, is_sel ? COL_LIME : COL_CARD_BG, true);
                disp_fill_rect(10, y + 2, 5, 40, is_sel ? COL_INK : COL_YELLOW_PILL);

                char disp_name[MAX_OS_NAME];
                format_os_display_name(s_os_list[k].name, disp_name, sizeof(disp_name));
                char sz[20];
                format_size(s_os_list[k].size_bytes, sz, sizeof(sz));

                disp_draw_utf8(20, y + 5, disp_name, COL_INK, LCD_H_RES - 52);
                disp_draw_text(20, y + 26, sz, is_sel ? COL_INK : COL_MUTED_INK, 1, 1);

                if (is_active) {
                    disp_draw_dot(LCD_H_RES - 22, y + 22, 5, COL_ACTIVE_DOT, COL_INK);
                } else {
                    disp_draw_utf8(LCD_H_RES - 32, y + 14, "★", COL_INK, 18);
                }
            }
            draw_footer("OK启动 长按移出 A返回");
            disp_flush();
        }

        while (1) {
            input_event_t ev = input_poll(100);
            if (ev == INPUT_BACK) return;
            if (count == 0) {
                if (ev == INPUT_OK) return;
                continue;
            }
            if (ev == INPUT_UP) {
                sel = (sel > 0) ? (sel - 1) : (count - 1);
                break;
            }
            if (ev == INPUT_DOWN) {
                sel = (sel + 1) % count;
                break;
            }
            if (ev == INPUT_OK) {
                int k = fav_idx[sel];
                do_switch_os(s_os_list[k].name, s_os_list[k].size_bytes);
                break;
            }
            if (ev == INPUT_OK_LONG) {
                int k = fav_idx[sel];
                sd_fav_toggle(s_os_list[k].name);
                s_fav_count = sd_fav_load(s_fav_list, MAX_OS_ITEMS);
                show_message("常用魔盒", "已移出常用魔盒", COL_YELLOW_PILL);
                break;
            }
        }
    }
}

static void do_switch_os_now(const char *os_name) {
    snprintf(s_prog_title, sizeof(s_prog_title), "正在切换系统");
    char err_msg[96] = {0};
    esp_err_t err = flasher_switch_os(os_name, s_active_os, on_flash_progress, err_msg, sizeof(err_msg));
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(400));
        sd_unmount();
        esp_restart();
    } else {
        show_message("写入失败", err_msg, COL_RED_ALERT);
    }
}

static void do_switch_os(const char *os_name, uint32_t size_bytes) {
    char sz[24], info[64], os_disp[MAX_OS_NAME];
    format_size(size_bytes, sz, sizeof(sz));
    format_os_display_name(os_name, os_disp, sizeof(os_disp));
    snprintf(info, sizeof(info), "大小：%s", sz);
    if (!confirm_dialog("确认切换到此系统？", os_disp, info, false)) {
        return;
    }
    do_switch_os_now(os_name);
}

// Screen: + 安装新玩法 (USB waiting + backup current OS)
static void screen_install_new(void) {
    while (1) {
        if (s_usb_prog_dirty) {
            s_usb_prog_dirty = false;
            snprintf(s_prog_title, sizeof(s_prog_title), "USB 传输");
            on_flash_progress(s_usb_prog_stage, s_usb_prog_pct);
            continue;
        }
        char boot_target[MAX_OS_NAME];
        if (!usb_sync_is_busy() && usb_sync_take_boot_request(boot_target, sizeof(boot_target))) {
            reload_sd(false);
            do_switch_os_now(boot_target);
            return;
        }
        if (s_need_reload && !usb_sync_is_busy()) {
            s_need_reload = false;
            reload_sd(false);
            return;
        }

        disp_clear_grid();
        draw_header("安装新玩法");

        disp_draw_card(8, 60, LCD_H_RES - 16, 126, COL_CARD_BG, true);
        disp_fill_rect(10, 62, LCD_H_RES - 20, 24, COL_LIME);
        disp_draw_text(18, 70, "USB PUSH READY", COL_INK, 1, 1);

        disp_draw_utf8(18, 98, "等待电脑通过 USB 推送", COL_INK, LCD_H_RES - 36);
        disp_draw_utf8(18, 122, "连接数据线后运行推送工具", COL_MUTED_INK, LCD_H_RES - 36);
        disp_draw_text(18, 152, "push_os_usb.py", COL_INK, 1, 1);

        disp_draw_card(8, 204, LCD_H_RES - 16, 46, COL_YELLOW_PILL, true);
        disp_draw_utf8(20, 219, "[OK] 备份当前系统到内存卡", COL_INK, LCD_H_RES - 36);

        draw_footer("OK备份当前  A返回");
        disp_flush();

        while (1) {
            char bt[MAX_OS_NAME];
            if (!usb_sync_is_busy() && usb_sync_take_boot_request(bt, sizeof(bt))) {
                reload_sd(false);
                do_switch_os_now(bt);
                return;
            }
            if (s_usb_prog_dirty || (s_need_reload && !usb_sync_is_busy())) {
                break;
            }
            input_event_t ev = input_poll(80);
            if (usb_sync_is_busy()) continue;
            if (ev == INPUT_BACK) return;
            if (ev == INPUT_OK) {
                if (confirm_dialog("确认备份当前系统？", "将保存到 /OS/backup_ota0.bin", "不会修改内部固件", false)) {
                    snprintf(s_prog_title, sizeof(s_prog_title), "正在备份系统");
                    char err_msg[96] = {0};
                    esp_err_t err = flasher_backup_current_os("backup_ota0.bin", on_flash_progress, err_msg, sizeof(err_msg));
                    if (err == ESP_OK) {
                        show_message("备份成功", "已保存 backup_ota0.bin", COL_LIME);
                        reload_sd(false);
                    } else {
                        show_message("备份失败", err_msg, COL_RED_ALERT);
                    }
                }
                break;
            }
        }
    }
}

// Screen: 安装历史
static void screen_history(void) {
    static history_entry_t hist[MAX_HISTORY_ITEMS];
    int count = sd_history_load(hist, MAX_HISTORY_ITEMS);
    int sel = 0;
    int scroll = 0;
    const int vis = 4;

    while (1) {
        disp_clear_grid();
        draw_header("安装历史");

        if (count == 0) {
            disp_draw_card(8, 76, LCD_H_RES - 16, 120, COL_CARD_BG, true);
            disp_draw_utf8(24, 108, "暂无历史记录", COL_INK, LCD_H_RES - 48);
            disp_draw_utf8(24, 140, "切换或安装后自动记录", COL_MUTED_INK, LCD_H_RES - 48);
            draw_footer("A返回");
            disp_flush();
        } else {
            for (int i = 0; i < vis && (scroll + i) < count; i++) {
                int idx = scroll + i;
                int y = 60 + i * 50;
                bool is_sel = (idx == sel);
                disp_draw_card(8, y, LCD_H_RES - 16, 44, is_sel ? COL_LIME : COL_CARD_BG, true);

                bool is_usb = (strcasecmp(hist[idx].action, "USB") == 0);
                disp_fill_rect(14, y + 6, 38, 18, is_usb ? COL_YELLOW_PILL : COL_DARK_BAR);
                disp_draw_utf8(17, y + 7, is_usb ? "推送" : "启动", is_usb ? COL_INK : COL_WHITE_TXT, 34);

                char h_disp[MAX_OS_NAME];
                format_os_display_name(hist[idx].name, h_disp, sizeof(h_disp));
                disp_draw_utf8(58, y + 13, h_disp, COL_INK, LCD_H_RES - 74);
            }
            draw_footer("OK启动  A返回");
            disp_flush();
        }

        while (1) {
            input_event_t ev = input_poll(100);
            if (ev == INPUT_BACK) return;
            if (count == 0) {
                if (ev == INPUT_OK) return;
                continue;
            }
            if (ev == INPUT_UP) {
                sel = (sel > 0) ? (sel - 1) : (count - 1);
                break;
            }
            if (ev == INPUT_DOWN) {
                sel = (sel + 1) % count;
                break;
            }
            if (ev == INPUT_OK) {
                char path[256];
                snprintf(path, sizeof(path), "%s/%.95s", OS_DIR_PATH, hist[sel].name);
                struct stat st;
                if (stat(path, &st) == 0 && st.st_size > 4096) {
                    do_switch_os(hist[sel].name, (uint32_t)st.st_size);
                } else {
                    show_message("写入失败", "文件不存在或已删除", COL_RED_ALERT);
                }
                break;
            }
        }
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + vis) scroll = sel - vis + 1;
    }
}

// Screen: 本机信息 (Battery + Flash/PSRAM/Heap + TF space + Quick Boot)
static void screen_device_info(void) {
    battery_read(&s_bat);

    while (1) {
        disp_clear_grid();
        draw_header("本机信息");

        // Card 1: Battery
        disp_draw_card(8, 56, LCD_H_RES - 16, 48, COL_CARD_BG, true);
        disp_fill_rect(10, 58, 5, 44, COL_YELLOW_PILL);
        disp_draw_utf8(20, 61, "电池电量", COL_MUTED_INK, 100);
        char b_line[48];
        if (s_bat.valid) {
            const char *st = s_bat.is_full ? "已充满" : (s_bat.charging ? "充电中" : "电池供电");
            snprintf(b_line, sizeof(b_line), "%d%%  %.2fV %s",
                     s_bat.percent, s_bat.voltage_mv / 1000.0, st);
        } else {
            snprintf(b_line, sizeof(b_line), "未接电池 (USB)");
        }
        disp_draw_utf8(20, 81, b_line, COL_INK, LCD_H_RES - 34);

        // Card 2: Memory (Flash / PSRAM / Heap)
        disp_draw_card(8, 110, LCD_H_RES - 16, 52, COL_CARD_BG, true);
        disp_fill_rect(10, 112, 5, 48, COL_LIME);
        disp_draw_utf8(20, 115, "内存信息", COL_MUTED_INK, 100);
        disp_draw_text(102, 119, "16M Flash/8M RAM", COL_INK, 1, 1);
        uint32_t free_heap = (uint32_t)(esp_get_free_heap_size() / 1024);
        uint32_t free_psram = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
        char m_line[48];
        snprintf(m_line, sizeof(m_line), "Heap:%luK  PSRAM:%luK",
                 (unsigned long)free_heap, (unsigned long)free_psram);
        disp_draw_text(20, 141, m_line, COL_INK, 1, 1);

        // Card 3: TF Card Storage
        disp_draw_card(8, 168, LCD_H_RES - 16, 46, COL_CARD_BG, true);
        disp_fill_rect(10, 170, 5, 42, COL_DARK_BAR);
        disp_draw_utf8(20, 173, "存储空间", COL_MUTED_INK, 100);
        char s_line[48];
        if (sd_is_mounted() && s_sd_space_ok) {
            char u_str[16], t_str[16];
            format_bytes(s_sd_used, u_str, sizeof(u_str));
            format_bytes(s_sd_total, t_str, sizeof(t_str));
            snprintf(s_line, sizeof(s_line), "TF %s / %s", u_str, t_str);
        } else {
            snprintf(s_line, sizeof(s_line), "未检测到内存卡");
        }
        disp_draw_utf8(20, 193, s_line, COL_INK, LCD_H_RES - 34);

        // Quick Boot Current OS button
        disp_draw_card(8, 222, LCD_H_RES - 16, 40, COL_LIME, true);
        disp_draw_utf8(20, 234, "> 启动当前系统（退出）", COL_INK, LCD_H_RES - 36);

        draw_footer("OK启动当前  A返回");
        disp_flush();

        while (1) {
            input_event_t ev = input_poll(100);
            if (ev == INPUT_BACK) return;
            if (ev == INPUT_OK) {
                if (confirm_dialog("确认退出启动器？", "将直接启动当前系统", "不会修改内部固件", false)) {
                    flasher_boot_current_os();
                }
                break;
            }
            if (ev == INPUT_ALT) {
                battery_read(&s_bat);
                break;
            }
        }
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "TOY OS / Magic Box Launcher starting...");

    ESP_ERROR_CHECK(disp_init());
    battery_init();
    battery_read(&s_bat);
    input_init();
    input_wait_release_all();

    reload_sd(true);

    // Check one-shot direct-switch request written by an OS's "TF魔盒应用" (/sdcard/OS/AUTOBOOT.TXT)
    if (sd_is_mounted()) {
        const char *auto_paths[2] = { "/sdcard/OS/AUTOBOOT.TXT", "/sdcard/OS/.auto_boot" };
        for (int i = 0; i < 2; i++) {
            FILE *af = fopen(auto_paths[i], "r");
            if (af) {
                char auto_target[MAX_OS_NAME] = {0};
                if (fgets(auto_target, sizeof(auto_target), af)) {
                    size_t len = strlen(auto_target);
                    while (len > 0 && (auto_target[len - 1] == '\r' || auto_target[len - 1] == '\n' || auto_target[len - 1] == ' ')) {
                        auto_target[--len] = '\0';
                    }
                }
                fclose(af);
                remove(auto_paths[i]);
                if (auto_target[0] && !strstr(auto_target, "..") && !strchr(auto_target, '/') && !strchr(auto_target, '\\')) {
                    ESP_LOGI(TAG, "Auto-boot request from TF魔盒应用 -> %s", auto_target);
                    do_switch_os_now(auto_target);
                }
                break;
            }
        }
        // Auto-heal any numbering gaps (e.g. 02_/03_/04_ -> 01_/02_/03_)
        sd_renumber_os_list();
        reload_sd(false);
    }

    usb_sync_init(on_usb_progress, on_usb_reload);

    int sel = 0;
    int scroll = 0;
    const int visible_rows = 4;
    int64_t last_bat_us = esp_timer_get_time();
    int64_t last_anim_us = last_bat_us;

    render_menu(sel, scroll);

    while (1) {
        if (s_usb_prog_dirty) {
            s_usb_prog_dirty = false;
            snprintf(s_prog_title, sizeof(s_prog_title), "USB 传输");
            on_flash_progress(s_usb_prog_stage, s_usb_prog_pct);
        }
        char boot_target[MAX_OS_NAME];
        if (!usb_sync_is_busy() && usb_sync_take_boot_request(boot_target, sizeof(boot_target))) {
            reload_sd(false);
            do_switch_os_now(boot_target);
        }
        if (s_need_reload && !usb_sync_is_busy()) {
            s_need_reload = false;
            reload_sd(false);
            sel = 0;
            scroll = 0;
            render_menu(sel, scroll);
        }

        // Refresh battery every 2 seconds, auto-detect hot-inserted TF card, & animate charging bar
        int64_t now_us = esp_timer_get_time();
        if (!usb_sync_is_busy() && (now_us - last_bat_us) >= 2000000LL) {
            last_bat_us = now_us;
            bool redraw = false;
            if (!sd_is_mounted()) {
                reload_sd(true);
                if (sd_is_mounted()) {
                    sd_renumber_os_list();
                    reload_sd(false);
                    sel = 0;
                    scroll = 0;
                    redraw = true;
                }
            }
            battery_info_t nb;
            battery_read(&nb);
            if (nb.percent != s_bat.percent || nb.charging != s_bat.charging ||
                nb.is_full != s_bat.is_full || nb.valid != s_bat.valid) {
                s_bat = nb;
                redraw = true;
            }
            if (redraw) {
                render_menu(sel, scroll);
            }
        } else if (!usb_sync_is_busy() && s_bat.valid && s_bat.charging && !s_bat.is_full &&
                   (now_us - last_anim_us) >= 450000LL) {
            last_anim_us = now_us;
            s_chg_anim = (s_chg_anim + 1) & 3;
            render_menu(sel, scroll);
        }

        input_event_t ev = input_poll(50);
        if (ev == INPUT_NONE || usb_sync_is_busy()) continue;

        int total = total_menu_items();

        if (ev == INPUT_UP) {
            sel = (sel > 0) ? (sel - 1) : (total - 1);
        } else if (ev == INPUT_DOWN) {
            sel = (sel + 1) % total;
        } else if (ev == INPUT_ALT) {
            battery_read(&s_bat);
            s_format_failed_once = false;
            reload_sd(true);
            sel = 0;
            scroll = 0;
        } else if (ev == INPUT_BACK) {
            if (confirm_dialog("确认退出启动器？", "将直接启动当前系统", "不会修改内部固件", false)) {
                flasher_boot_current_os();
            }
        } else if (ev == INPUT_OK_LONG) {
            // Long-press OK on an OS item -> manage (add/remove 常用魔盒 or delete)
            if (sd_is_mounted() && sel < s_os_count) {
                bool is_fav = is_os_fav(s_os_list[sel].name);
                int act = os_manage_dialog(s_os_list[sel].name, is_fav);
                if (act == 1) {
                    bool added = sd_fav_toggle(s_os_list[sel].name);
                    s_fav_count = sd_fav_load(s_fav_list, MAX_OS_ITEMS);
                    show_message("常用魔盒", added ? "已加入常用魔盒" : "已移出常用魔盒",
                                 added ? COL_LIME : COL_YELLOW_PILL);
                } else if (act == 2) {
                    char del_disp[MAX_OS_NAME];
                    format_os_display_name(s_os_list[sel].name, del_disp, sizeof(del_disp));
                    if (confirm_dialog("确认删除此系统？", del_disp, "将从内存卡永久删除", true)) {
                        if (sd_delete_os(s_os_list[sel].name)) {
                            show_message("删除成功", "已从内存卡删除", COL_LIME);
                            reload_sd(false);
                            sel = 0;
                            scroll = 0;
                        } else {
                            show_message("删除失败", "无法删除文件", COL_RED_ALERT);
                        }
                    }
                }
            }
        } else if (ev == INPUT_OK) {
            if (!sd_is_mounted()) {
                flasher_boot_current_os();
            } else if (sel < s_os_count) {
                do_switch_os(s_os_list[sel].name, s_os_list[sel].size_bytes);
            } else if (sel == s_os_count) {
                screen_favorites();
            } else if (sel == s_os_count + 1) {
                screen_install_new();
            } else if (sel == s_os_count + 2) {
                screen_history();
            } else {
                screen_device_info();
            }
        }

        total = total_menu_items();
        if (sel >= total) sel = total - 1;
        if (sel < 0) sel = 0;
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + visible_rows) scroll = sel - visible_rows + 1;

        render_menu(sel, scroll);
    }
}
