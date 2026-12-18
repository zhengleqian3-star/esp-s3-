#include "board_pins.h"
#include "display.h"
#include "input.h"
#include "sdcard.h"
#include "flasher.h"
#include "usb_sync.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "multiboot";

static os_entry_t s_os_list[MAX_OS_ITEMS];
static int s_os_count = 0;
static char s_active_os[MAX_OS_NAME] = {0};
static volatile bool s_need_reload = false;
static volatile bool s_usb_prog_dirty = false;
static volatile int s_usb_prog_pct = 0;
static char s_usb_prog_stage[64] = {0};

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

static int total_menu_items(void) {
    return sd_is_mounted() ? (s_os_count + 2) : 1;
}

static void format_size(uint32_t bytes, char *out, size_t len) {
    if (bytes >= 1024 * 1024) {
        snprintf(out, len, "%.2fMB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, len, "%luKB", (unsigned long)(bytes / 1024));
    }
}

static void draw_header(const char *title, const char *subtitle) {
    disp_fill_rect(0, 0, LCD_H_RES, 64, COL_HEADER);
    disp_draw_utf8(12, 22, title, COL_ACCENT, LCD_H_RES - 24);
    disp_draw_utf8(12, 42, subtitle, COL_MUTED, LCD_H_RES - 24);
    disp_fill_rect(0, 64, LCD_H_RES, 2, COL_BORDER);
}

static void draw_footer(const char *hint) {
    disp_fill_rect(0, LCD_V_RES - 36, LCD_H_RES, 2, COL_BORDER);
    disp_fill_rect(0, LCD_V_RES - 34, LCD_H_RES, 34, COL_HEADER);
    disp_draw_utf8(10, LCD_V_RES - 28, hint, COL_MUTED, LCD_H_RES - 20);
}

static void render_menu(int sel, int scroll) {
    disp_clear(COL_BG);

    char sub[96];
    if (!sd_is_mounted()) {
        if (sd_get_status() == SD_STATUS_BAD_FS) {
            snprintf(sub, sizeof(sub), "内存卡格式不支持");
        } else {
            snprintf(sub, sizeof(sub), "未检测到内存卡");
        }
    } else if (s_active_os[0]) {
        snprintf(sub, sizeof(sub), "当前系统：%.40s", s_active_os);
    } else {
        snprintf(sub, sizeof(sub), "已识别内存卡，共 %d 个系统", s_os_count);
    }
    draw_header("口袋多系统启动器", sub);

    const int list_y = 72;
    const int row_h = 38;
    const int visible_rows = 5;
    int total = total_menu_items();

    if (!sd_is_mounted()) {
        bool bad_fs = (sd_get_status() == SD_STATUS_BAD_FS);
        disp_fill_rect(10, 78, LCD_H_RES - 20, 114, COL_CARD);
        disp_draw_rect(10, 78, LCD_H_RES - 20, 114, bad_fs ? COL_YELLOW : COL_RED);

        if (bad_fs) {
            disp_draw_utf8(18, 88, "内存卡格式不支持", COL_YELLOW, LCD_H_RES - 36);
            disp_draw_utf8(18, 112, "请格式化为 FAT32 格式", COL_WHITE, LCD_H_RES - 36);
            disp_draw_utf8(18, 136, "将固件 .bin 放入 /OS/ 目录", COL_MUTED, LCD_H_RES - 36);
            disp_draw_utf8(18, 162, "按 B 键重新检测", COL_ACCENT, LCD_H_RES - 36);
        } else {
            disp_draw_utf8(18, 88, "未检测到内存卡", COL_RED, LCD_H_RES - 36);
            disp_draw_utf8(18, 112, "请插入 FAT32 格式内存卡", COL_WHITE, LCD_H_RES - 36);
            disp_draw_utf8(18, 136, "将固件 .bin 放入 /OS/ 目录", COL_MUTED, LCD_H_RES - 36);
            disp_draw_utf8(18, 162, "插卡后按 B 键刷新", COL_YELLOW, LCD_H_RES - 36);
        }

        disp_fill_rect(10, 206, LCD_H_RES - 20, 40, COL_SEL);
        disp_draw_rect(10, 206, LCD_H_RES - 20, 40, COL_ACCENT);
        disp_draw_utf8(22, 218, "> 启动当前系统", COL_WHITE, LCD_H_RES - 44);

        draw_footer("按压确认启动  B键刷新");
        disp_flush();
        return;
    }

    if (s_os_count == 0) {
        disp_fill_rect(10, 60, LCD_H_RES - 20, 66, COL_CARD);
        disp_draw_rect(10, 60, LCD_H_RES - 20, 66, COL_YELLOW);
        disp_draw_utf8(18, 68, "目录 /OS/ 下暂无 .bin 固件", COL_YELLOW, LCD_H_RES - 36);
        disp_draw_utf8(18, 94, "请复制 ESP32-S3 固件到 /OS/", COL_MUTED, LCD_H_RES - 36);
    }

    int start_y = (s_os_count == 0) ? 136 : list_y;
    int max_vis = (s_os_count == 0) ? 3 : visible_rows;

    for (int i = 0; i < max_vis && (scroll + i) < total; i++) {
        int idx = scroll + i;
        int y = start_y + i * (row_h + 5);
        bool is_sel = (idx == sel);

        disp_fill_rect(8, y, LCD_H_RES - 16, row_h, is_sel ? COL_SEL : COL_CARD);
        disp_draw_rect(8, y, LCD_H_RES - 16, row_h, is_sel ? COL_ACCENT : COL_BORDER);

        if (idx < s_os_count) {
            bool is_active = (s_active_os[0] && strcasecmp(s_os_list[idx].name, s_active_os) == 0);
            char sz[24];
            format_size(s_os_list[idx].size_bytes, sz, sizeof(sz));

            disp_draw_utf8(14, y + 3, s_os_list[idx].name, COL_WHITE, LCD_H_RES - 28);
            char info[64];
            if (is_active) {
                snprintf(info, sizeof(info), "%s  [当前使用]", sz);
                disp_draw_utf8(14, y + 20, info, is_sel ? COL_YELLOW : COL_GREEN, LCD_H_RES - 28);
            } else {
                snprintf(info, sizeof(info), "大小：%s", sz);
                disp_draw_utf8(14, y + 20, info, is_sel ? COL_WHITE : COL_MUTED, LCD_H_RES - 28);
            }
        } else if (idx == s_os_count) {
            disp_draw_utf8(16, y + 11, "[+] 备份当前系统到内存卡", COL_YELLOW, LCD_H_RES - 32);
        } else {
            disp_draw_utf8(16, y + 11, "[>] 启动当前系统（退出）", COL_GREEN, LCD_H_RES - 32);
        }
    }

    draw_footer("旋钮选择 按压确认 B刷新");
    disp_flush();
}

// Returns: 0 = cancel/back, 1 = switch & boot, 2 = delete
static int os_action_dialog(const char *os_name, const char *size_str) {
    int choice = 0; // 0: switch, 1: delete, 2: back
    const char *labels[3] = {
        "切换并启动此系统",
        "删除此系统镜像",
        "返回列表"
    };
    const uint16_t colors[3] = { COL_GREEN, COL_RED, COL_MUTED };

    while (1) {
        disp_clear(COL_BG);
        draw_header("操作菜单", os_name);

        disp_draw_utf8(14, 72, size_str, COL_MUTED, LCD_H_RES - 28);

        for (int i = 0; i < 3; i++) {
            int y = 98 + i * 48;
            bool is_sel = (i == choice);
            disp_fill_rect(12, y, LCD_H_RES - 24, 40, is_sel ? COL_SEL : COL_CARD);
            disp_draw_rect(12, y, LCD_H_RES - 24, 40, is_sel ? COL_WHITE : COL_BORDER);
            if (is_sel) disp_draw_rect(13, y + 1, LCD_H_RES - 26, 38, COL_WHITE);
            disp_draw_utf8(22, y + 12, labels[i], is_sel ? COL_WHITE : colors[i], LCD_H_RES - 44);
        }

        draw_footer("旋钮选择 按压确认 A返回");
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

static bool confirm_dialog(const char *title, const char *line1, const char *line2) {
    bool pick_yes = true;
    while (1) {
        disp_clear(COL_BG);
        draw_header("口袋多系统启动器", "确认操作");

        disp_fill_rect(10, 76, LCD_H_RES - 20, 158, COL_CARD);
        disp_draw_rect(10, 76, LCD_H_RES - 20, 158, COL_ACCENT);

        disp_draw_utf8(18, 90, title, COL_YELLOW, LCD_H_RES - 36);
        disp_draw_utf8(18, 120, line1, COL_WHITE, LCD_H_RES - 36);
        disp_draw_utf8(18, 146, line2, COL_MUTED, LCD_H_RES - 36);

        // Yes button
        disp_fill_rect(18, 184, 94, 36, pick_yes ? COL_GREEN : COL_BG);
        disp_draw_rect(18, 184, 94, 36, pick_yes ? COL_WHITE : COL_BORDER);
        if (pick_yes) disp_draw_rect(19, 185, 92, 34, COL_WHITE);
        disp_draw_utf8(46, 194, "确认", pick_yes ? COL_BG : COL_MUTED, 80);

        // No button
        disp_fill_rect(128, 184, 94, 36, !pick_yes ? COL_RED : COL_BG);
        disp_draw_rect(128, 184, 94, 36, !pick_yes ? COL_WHITE : COL_BORDER);
        if (!pick_yes) disp_draw_rect(129, 185, 92, 34, COL_WHITE);
        disp_draw_utf8(156, 194, "取消", !pick_yes ? COL_WHITE : COL_MUTED, 80);

        draw_footer("旋钮选择 按压确认 A取消");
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

static char s_prog_title[64] = {0};

static void on_flash_progress(const char *stage, int percent) {
    disp_clear(COL_BG);
    draw_header("口袋多系统启动器", s_prog_title);

    disp_fill_rect(10, 82, LCD_H_RES - 20, 140, COL_CARD);
    disp_draw_rect(10, 82, LCD_H_RES - 20, 140, COL_BORDER);

    disp_draw_utf8(18, 98, stage, COL_WHITE, LCD_H_RES - 36);
    disp_draw_progress(18, 128, LCD_H_RES - 36, 26, percent, COL_ACCENT);

    char pct_str[16];
    snprintf(pct_str, sizeof(pct_str), "%d%%", percent);
    disp_draw_text(98, 170, pct_str, COL_YELLOW, 2, 2);

    draw_footer("请勿断电或拔卡！");
    disp_flush();
}

static void show_message(const char *title, const char *msg, uint16_t color) {
    disp_clear(COL_BG);
    draw_header("口袋多系统启动器", title);
    disp_fill_rect(10, 88, LCD_H_RES - 20, 120, COL_CARD);
    disp_draw_rect(10, 88, LCD_H_RES - 20, 120, color);
    disp_draw_utf8(18, 114, msg, color, LCD_H_RES - 36);
    disp_draw_utf8(18, 162, "按任意键返回...", COL_MUTED, LCD_H_RES - 36);
    draw_footer("按 确认 / A / B 继续");
    disp_flush();

    while (1) {
        input_event_t ev = input_poll(100);
        if (ev == INPUT_OK || ev == INPUT_BACK || ev == INPUT_ALT) break;
    }
}

static void reload_sd(void) {
    sd_unmount();
    if (sd_mount() == ESP_OK) {
        s_os_count = sd_scan_os_list(s_os_list, MAX_OS_ITEMS);
        sd_read_active_os(s_active_os, sizeof(s_active_os));
    } else {
        s_os_count = 0;
        s_active_os[0] = '\0';
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "Pocket MultiBoot Launcher starting...");

    ESP_ERROR_CHECK(disp_init());
    input_init();
    input_wait_release_all();

    reload_sd();
    usb_sync_init(on_usb_progress, on_usb_reload);

    int sel = 0;
    int scroll = 0;
    const int visible_rows = 5;

    render_menu(sel, scroll);

    while (1) {
        if (s_usb_prog_dirty) {
            s_usb_prog_dirty = false;
            snprintf(s_prog_title, sizeof(s_prog_title), "USB 传输");
            on_flash_progress(s_usb_prog_stage, s_usb_prog_pct);
        }
        if (s_need_reload && !usb_sync_is_busy()) {
            s_need_reload = false;
            reload_sd();
            sel = 0;
            scroll = 0;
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
            reload_sd();
            sel = 0;
            scroll = 0;
        } else if (ev == INPUT_BACK) {
            if (confirm_dialog("确认退出启动器？", "将直接启动当前系统", "不会修改内部固件")) {
                flasher_boot_current_os();
            }
        } else if (ev == INPUT_OK) {
            if (!sd_is_mounted()) {
                flasher_boot_current_os();
            } else if (sel < s_os_count) {
                char sz[24];
                format_size(s_os_list[sel].size_bytes, sz, sizeof(sz));
                char info[64];
                snprintf(info, sizeof(info), "大小：%s", sz);
                int act = os_action_dialog(s_os_list[sel].name, info);
                if (act == 1) {
                    if (confirm_dialog("确认切换到此系统？", s_os_list[sel].name, info)) {
                        snprintf(s_prog_title, sizeof(s_prog_title), "正在切换系统");
                        char err_msg[96] = {0};
                        esp_err_t err = flasher_switch_os(s_os_list[sel].name,
                                                          s_active_os,
                                                          on_flash_progress,
                                                          err_msg, sizeof(err_msg));
                        if (err == ESP_OK) {
                            vTaskDelay(pdMS_TO_TICKS(600));
                            sd_unmount();
                            esp_restart();
                        } else {
                            show_message("写入失败", err_msg, COL_RED);
                        }
                    }
                } else if (act == 2) {
                    if (confirm_dialog("确认删除此系统？", s_os_list[sel].name, "将从内存卡永久删除")) {
                        if (sd_delete_os(s_os_list[sel].name)) {
                            show_message("删除成功", "已从内存卡删除", COL_GREEN);
                            reload_sd();
                            sel = 0;
                            scroll = 0;
                        } else {
                            show_message("删除失败", "无法删除文件", COL_RED);
                        }
                    }
                }
            } else if (sel == s_os_count) {
                if (confirm_dialog("确认备份当前系统？", "将保存到 /OS/backup_ota0.bin", "不会修改内部固件")) {
                    snprintf(s_prog_title, sizeof(s_prog_title), "正在备份系统");
                    char err_msg[96] = {0};
                    esp_err_t err = flasher_backup_current_os("backup_ota0.bin",
                                                              on_flash_progress,
                                                              err_msg, sizeof(err_msg));
                    if (err == ESP_OK) {
                        show_message("备份成功", "已保存 backup_ota0.bin", COL_GREEN);
                        reload_sd();
                    } else {
                        show_message("备份失败", err_msg, COL_RED);
                    }
                }
            } else {
                flasher_boot_current_os();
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
