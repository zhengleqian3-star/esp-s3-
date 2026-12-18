#include "usb_sync.h"
#include "board_pins.h"
#include "sdcard.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "esp_crc.h"
#include "esp_heap_caps.h"

static flash_progress_cb_t s_prog_cb = NULL;
static usb_reload_cb_t s_reload_cb = NULL;
static volatile bool s_busy = false;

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
    FILE *f = fopen(path, "wb");
    if (!f) {
        usb_write_str("ERR OPEN_FAIL\n");
        return;
    }

    const size_t max_chunk = 8192;
    uint8_t *buf = heap_caps_malloc(max_chunk, MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        usb_write_str("ERR OOM\n");
        return;
    }

    s_busy = true;
    if (s_prog_cb) s_prog_cb("正在通过 USB 接收固件...", 0);
    usb_write_str("READY\n");

    uint32_t received = 0;
    int last_pct = -1;
    bool ok = true;

    while (received < total_size) {
        uint8_t hdr[8];
        if (!usb_read_exact(hdr, 8, 5000)) {
            ok = false;
            break;
        }
        uint32_t clen = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
        uint32_t ccrc = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);

        if (clen == 0 || clen > max_chunk || received + clen > total_size) {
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

        int pct = (int)((received * 100ULL) / total_size);
        if (pct != last_pct && s_prog_cb) {
            last_pct = pct;
            s_prog_cb("正在通过 USB 接收固件...", pct);
        }
    }

    free(buf);
    fclose(f);

    if (ok) {
        sd_history_record(name, "USB");
        if (s_prog_cb) s_prog_cb("USB 传输完成", 100);
        usb_write_str("DONE\n");
    } else {
        remove(path);
        usb_write_str("ERR ABORT\n");
    }

    s_busy = false;
    if (s_reload_cb) s_reload_cb();
}

static void usb_sync_task(void *arg) {
    (void)arg;
    char line[192];
    while (1) {
        int len = usb_read_line(line, sizeof(line));
        if (len <= 0) continue;

        if (strcmp(line, "MB_PING") == 0) {
            usb_write_str("MB_PONG\n");
        } else if (strcmp(line, "MB_FORMAT") == 0) {
            s_busy = true;
            if (s_prog_cb) s_prog_cb("正在格式化内存卡为 FAT32...", 50);
            esp_err_t err = sd_format_fat32();
            s_busy = false;
            if (err == ESP_OK) {
                usb_write_str("MB_OK\n");
            } else {
                usb_write_str("ERR FORMAT_FAIL\n");
            }
            if (s_reload_cb) s_reload_cb();
        } else if (strncmp(line, "MB_PUT ", 7) == 0) {
            char fname[128] = {0};
            unsigned long fsize = 0;
            if (sscanf(line + 7, "%127s %lu", fname, &fsize) == 2) {
                handle_put(fname, (uint32_t)fsize);
            } else {
                usb_write_str("ERR ARGS\n");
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
