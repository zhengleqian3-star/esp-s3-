#include "usb_sync.h"
#include "board_pins.h"
#include "sdcard.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "esp_crc.h"
#include "esp_heap_caps.h"

static flash_progress_cb_t s_prog_cb = NULL;
static usb_reload_cb_t s_reload_cb = NULL;
static volatile bool s_busy = false;
static volatile bool s_boot_req_pending = false;
static char s_boot_req_name[MAX_OS_NAME] = {0};

static void usb_write_str(const char *s) {
    size_t len = strlen(s);
    size_t off = 0;
    while (off < len) {
        int w = usb_serial_jtag_write_bytes(s + off, len - off, pdMS_TO_TICKS(500));
        if (w <= 0) break;
        off += (size_t)w;
    }
}

static bool usb_read_exact(uint8_t *dst, size_t len, uint32_t timeout_ms) {
    size_t got = 0;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    while (got < len) {
        TickType_t now = xTaskGetTickCount();
        if (now >= deadline) return false;
        int n = usb_serial_jtag_read_bytes(dst + got, len - got, pdMS_TO_TICKS(50));
        if (n > 0) {
            got += (size_t)n;
            deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
        }
    }
    return true;
}

static int usb_read_line(char *buf, size_t max_len) {
    size_t pos = 0;
    while (pos + 1 < max_len) {
        uint8_t ch = 0;
        int n = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
        if (n <= 0) {
            if (pos == 0) return 0;
            continue;
        }
        if (ch == '\r') continue;
        if (ch == '\n') {
            buf[pos] = '\0';
            return (int)pos;
        }
        buf[pos++] = (char)ch;
    }
    buf[pos] = '\0';
    return (int)pos;
}

static bool is_valid_rel_path(const char *rel) {
    if (!rel || !rel[0] || rel[0] == '/' || strstr(rel, "..") || strchr(rel, '\\')) {
        return false;
    }
    return (strncmp(rel, "OS/", 3) == 0 ||
            strncmp(rel, "GAMES/", 6) == 0 ||
            strncmp(rel, "APPS/", 5) == 0);
}

static void mkdir_parents(const char *full_path) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%.255s", full_path);
    for (char *p = tmp + strlen(SD_MOUNT_POINT) + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0775);
            *p = '/';
        }
    }
}

static void handle_stat(const char *rel_path) {
    if (!sd_is_mounted()) {
        if (sd_mount() != ESP_OK) {
            usb_write_str("ERR NO_SD\n");
            return;
        }
    }
    if (!is_valid_rel_path(rel_path)) {
        usb_write_str("ERR BAD_PATH\n");
        return;
    }
    char full_path[256];
    snprintf(full_path, sizeof(full_path), "%s/%.230s", SD_MOUNT_POINT, rel_path);
    struct stat st;
    if (stat(full_path, &st) == 0 && S_ISREG(st.st_mode)) {
        char resp[48];
        snprintf(resp, sizeof(resp), "EXISTS %lu\n", (unsigned long)st.st_size);
        usb_write_str(resp);
    } else {
        usb_write_str("MISSING\n");
    }
}

static void handle_put_common(const char *full_path, const char *os_hist_name, uint32_t total_size) {
    mkdir_parents(full_path);
    FILE *f = fopen(full_path, "wb");
    if (!f) {
        usb_write_str("ERR OPEN_FAIL\n");
        return;
    }

    const size_t max_chunk = 8192;
    uint8_t *buf = heap_caps_malloc(max_chunk, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) buf = heap_caps_malloc(max_chunk, MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        usb_write_str("ERR OOM\n");
        return;
    }

    s_busy = true;
    if (s_prog_cb) s_prog_cb("正在通过 USB 接收固件...", 0);
    usb_write_str("READY\n");

    uint64_t received = 0;
    int last_pct = -1;
    bool ok = true;

    while (received < (uint64_t)total_size) {
        uint8_t hdr[8];
        if (!usb_read_exact(hdr, 8, 5000)) {
            ok = false;
            break;
        }
        uint32_t clen = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
        uint32_t ccrc = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);

        if (clen == 0 || clen > max_chunk || received + (uint64_t)clen > (uint64_t)total_size) {
            usb_write_str("NAK\n");
            ok = false;
            break;
        }
        if (!usb_read_exact(buf, clen, 5000)) {
            ok = false;
            break;
        }
        uint32_t calc = esp_crc32_le(0, buf, clen);
        if (calc != ccrc) {
            usb_write_str("NAK\n");
            continue; // host can retry this chunk
        }
        if (fwrite(buf, 1, clen, f) != clen) {
            usb_write_str("ERR WRITE\n");
            ok = false;
            break;
        }
        received += clen;
        usb_write_str("ACK\n");

        int pct = (total_size > 0) ? (int)((received * 100ULL) / total_size) : 100;
        if (pct != last_pct && s_prog_cb) {
            last_pct = pct;
            s_prog_cb("正在通过 USB 接收固件...", pct);
        }
    }

    free(buf);
    fclose(f);

    if (ok) {
        if (os_hist_name && os_hist_name[0]) {
            sd_history_record(os_hist_name, "USB");
        }
        if (s_prog_cb) s_prog_cb("USB 传输完成", 100);
        usb_write_str("DONE\n");
    } else {
        remove(full_path);
        usb_write_str("ERR ABORT\n");
    }

    s_busy = false;
    if (s_reload_cb) s_reload_cb();
}

static void handle_put(const char *name, uint32_t total_size) {
    if (!sd_is_mounted()) {
        if (sd_mount() != ESP_OK) {
            usb_write_str("ERR NO_SD\n");
            return;
        }
    }
    if (!name || !name[0] || strstr(name, "..") || strchr(name, '/') || strchr(name, '\\')) {
        usb_write_str("ERR BAD_NAME\n");
        return;
    }
    if (total_size < 4096 || total_size > 14 * 1024 * 1024) {
        usb_write_str("ERR BAD_SIZE\n");
        return;
    }

    char path[256];
    snprintf(path, sizeof(path), "%s/%.95s", OS_DIR_PATH, name);
    handle_put_common(path, name, total_size);
}

static void handle_put_path(const char *rel_path, uint32_t total_size) {
    if (!sd_is_mounted()) {
        if (sd_mount() != ESP_OK) {
            usb_write_str("ERR NO_SD\n");
            return;
        }
    }
    if (!is_valid_rel_path(rel_path)) {
        usb_write_str("ERR BAD_PATH\n");
        return;
    }
    // FAT32 physical single-file ceiling is 4 GiB - 1 (0xFFFFFFFF)
    if (total_size > 0xFFFFF000UL) {
        usb_write_str("ERR BAD_SIZE\n");
        return;
    }
    uint64_t free_bytes = 0;
    if (sd_get_space_info(NULL, &free_bytes, NULL) && (uint64_t)total_size > free_bytes) {
        usb_write_str("ERR NO_SPACE\n");
        return;
    }

    char path[256];
    snprintf(path, sizeof(path), "%s/%.230s", SD_MOUNT_POINT, rel_path);
    const char *hist = (strncmp(rel_path, "OS/", 3) == 0 && !strchr(rel_path + 3, '/')) ? (rel_path + 3) : NULL;
    handle_put_common(path, hist, total_size);
}

static void usb_sync_task(void *arg) {
    (void)arg;
    char line[256];
    while (1) {
        int len = usb_read_line(line, sizeof(line));
        if (len <= 0) continue;

        if (strcmp(line, "MB_PING") == 0) {
            usb_write_str("MB_PONG\n");
        } else if (strcmp(line, "MB_FORMAT") == 0) {
            s_busy = true;
            if (s_prog_cb) s_prog_cb("正在准备格式化 FAT32...", 2);
            esp_err_t err = sd_format_fat32(s_prog_cb);
            s_busy = false;
            if (err == ESP_OK) {
                usb_write_str("MB_OK\n");
            } else {
                usb_write_str("ERR FORMAT_FAIL\n");
            }
            if (s_reload_cb) s_reload_cb();
        } else if (strncmp(line, "MB_STAT ", 8) == 0) {
            handle_stat(line + 8);
        } else if (strncmp(line, "MB_LIST", 7) == 0) {
            const char *sub = (line[7] == ' ' && line[8]) ? (line + 8) : "OS";
            if (strstr(sub, "..") || sub[0] == '/') {
                usb_write_str("ERR BAD_PATH\n");
            } else {
                static char dirp[256], fp[520], out[320];
                snprintf(dirp, sizeof(dirp), "%s/%.200s", SD_MOUNT_POINT, sub);
                DIR *d = opendir(dirp);
                if (!d) {
                    usb_write_str("ERR OPENDIR\n");
                } else {
                    struct dirent *e;
                    while ((e = readdir(d)) != NULL) {
                        if (e->d_name[0] == '.') continue;
                        struct stat st;
                        snprintf(fp, sizeof(fp), "%.250s/%.255s", dirp, e->d_name);
                        unsigned long sz = (stat(fp, &st) == 0) ? (unsigned long)st.st_size : 0;
                        snprintf(out, sizeof(out), "FILE %.255s %lu\n", e->d_name, sz);
                        usb_write_str(out);
                    }
                    closedir(d);
                    usb_write_str("END\n");
                }
            }
        } else if (strncmp(line, "MB_DEL ", 7) == 0) {
            const char *rel = line + 7;
            if (!rel[0] || strstr(rel, "..") || rel[0] == '/' || strchr(rel, '\\')) {
                usb_write_str("ERR BAD_PATH\n");
            } else {
                static char fp[300];
                snprintf(fp, sizeof(fp), "%s/%.240s", SD_MOUNT_POINT, rel);
                if (unlink(fp) == 0) {
                    usb_write_str("OK\n");
                    if (s_reload_cb) s_reload_cb();
                } else {
                    usb_write_str("ERR DEL_FAIL\n");
                }
            }
        } else if (strncmp(line, "MB_PUT_PATH ", 12) == 0) {
            char rel[200] = {0};
            unsigned long fsize = 0;
            if (sscanf(line + 12, "%199s %lu", rel, &fsize) == 2) {
                handle_put_path(rel, (uint32_t)fsize);
            } else {
                usb_write_str("ERR ARGS\n");
            }
        } else if (strncmp(line, "MB_PUT ", 7) == 0) {
            char fname[128] = {0};
            unsigned long fsize = 0;
            if (sscanf(line + 7, "%127s %lu", fname, &fsize) == 2) {
                handle_put(fname, (uint32_t)fsize);
            } else {
                usb_write_str("ERR ARGS\n");
            }
        } else if (strncmp(line, "MB_BOOT ", 8) == 0) {
            const char *fname = line + 8;
            if (!fname[0] || strstr(fname, "..") || strchr(fname, '/') || strchr(fname, '\\')) {
                usb_write_str("ERR BAD_NAME\n");
            } else {
                snprintf(s_boot_req_name, sizeof(s_boot_req_name), "%.95s", fname);
                s_boot_req_pending = true;
                usb_write_str("BOOTING\n");
            }
        }
    }
}

void usb_sync_init(flash_progress_cb_t prog_cb, usb_reload_cb_t reload_cb) {
    s_prog_cb = prog_cb;
    s_reload_cb = reload_cb;

    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 4096,
        .rx_buffer_size = 16384,
    };
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
        xTaskCreate(usb_sync_task, "mb-usb", 12288, NULL, 4, NULL);
    }
}

bool usb_sync_is_busy(void) {
    return s_busy;
}

bool usb_sync_take_boot_request(char *out_name, size_t max_len) {
    if (!s_boot_req_pending) return false;
    s_boot_req_pending = false;
    if (out_name && max_len > 0) {
        snprintf(out_name, max_len, "%s", s_boot_req_name);
    }
    return true;
}
