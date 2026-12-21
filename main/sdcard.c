#include "sdcard.h"
#include "board_pins.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ff.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard";
static sdmmc_card_t *s_card = NULL;
static sd_status_t s_status = SD_STATUS_NO_CARD;

esp_err_t sd_mount(void) {
    if (s_card) return ESP_OK;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; // 20 MHz reliable on 1-bit internal pull-up

    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.width = 1;
    slot_cfg.clk = PIN_SD_CLK;
    slot_cfg.cmd = PIN_SD_CMD;
    slot_cfg.d0 = PIN_SD_D0;
    slot_cfg.d1 = GPIO_NUM_NC;
    slot_cfg.d2 = GPIO_NUM_NC;
    slot_cfg.d3 = GPIO_NUM_NC;
    slot_cfg.cd = GPIO_NUM_NC;
    slot_cfg.wp = GPIO_NUM_NC;
    slot_cfg.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &s_card);
    if (err != ESP_OK && err != ESP_FAIL) {
        // Retry at conservative 10 MHz for picky / high-capacity / long-trace TF cards
        ESP_LOGW(TAG, "SD mount @ 20MHz failed (%s), retrying @ 10MHz...", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(60));
        host.max_freq_khz = 10000;
        err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &s_card);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed: %s", esp_err_to_name(err));
        s_card = NULL;
        // ESP_FAIL means card responded over SDMMC, but filesystem is not FAT32 (e.g. exFAT)
        s_status = (err == ESP_FAIL) ? SD_STATUS_BAD_FS : SD_STATUS_NO_CARD;
        return err;
    }

    s_status = SD_STATUS_OK;

    // Ensure /sdcard/OS, /sdcard/OS/.nvs, /sdcard/GAMES, /sdcard/APPS exist
    mkdir(OS_DIR_PATH, 0775);
    mkdir(NVS_DIR_PATH, 0775);
    mkdir("/sdcard/GAMES", 0775);
    mkdir("/sdcard/APPS", 0775);

    ESP_LOGI(TAG, "SD mounted: %s", s_card->cid.name);
    return ESP_OK;
}

static inline void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

// Fast DMA multi-sector FAT32 formatter (avoids ESP-IDF f_mkfs 4KB PSRAM fallback
// which degraded to 512B single-sector CMD24 writes taking 3-6 minutes on 64GB+ cards).
esp_err_t sd_format_fat32(sd_format_progress_cb_t cb) {
    sd_unmount();

    if (cb) cb("正在识别内存卡容量...", 5);

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.width = 1;
    slot_cfg.clk = PIN_SD_CLK;
    slot_cfg.cmd = PIN_SD_CMD;
    slot_cfg.d0 = PIN_SD_D0;
    slot_cfg.d1 = GPIO_NUM_NC;
    slot_cfg.d2 = GPIO_NUM_NC;
    slot_cfg.d3 = GPIO_NUM_NC;
    slot_cfg.cd = GPIO_NUM_NC;
    slot_cfg.wp = GPIO_NUM_NC;
    slot_cfg.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    sdmmc_card_t *card = calloc(1, sizeof(sdmmc_card_t));
    if (!card) {
        s_status = SD_STATUS_NO_CARD;
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = host.init();
    if (err != ESP_OK) {
        free(card);
        s_status = SD_STATUS_NO_CARD;
        return err;
    }

    err = sdmmc_host_init_slot(host.slot, &slot_cfg);
    if (err == ESP_OK) {
        err = sdmmc_card_init(&host, card);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Fast format: sdmmc_card_init failed: %s", esp_err_to_name(err));
        host.deinit();
        free(card);
        s_status = SD_STATUS_NO_CARD;
        return err;
    }

    uint64_t total_sectors = card->csd.capacity;
    uint32_t ss = card->csd.sector_size;
    ESP_LOGI(TAG, "Fast FAT32 format '%s': %llu sectors (%.1f GB), ss=%lu",
             card->cid.name, (unsigned long long)total_sectors,
             ((double)total_sectors * (double)ss) / (1024.0 * 1024.0 * 1024.0),
             (unsigned long)ss);

    // Fallback to ESP-IDF f_mkfs only for tiny cards (< 260 MB) or non-512B sector size
    if (ss != 512 || total_sectors < 540000ULL) {
        host.deinit();
        free(card);
        if (cb) cb("正在格式化小容量内存卡...", 40);
        esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
            .format_if_mount_failed = true,
            .max_files = 6,
            .allocation_unit_size = 16 * 1024,
        };
        err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &s_card);
        if (err != ESP_OK) {
            s_card = NULL;
            s_status = SD_STATUS_NO_CARD;
            return err;
        }
        s_status = SD_STATUS_OK;
        mkdir(OS_DIR_PATH, 0775);
        mkdir(NVS_DIR_PATH, 0775);
        mkdir("/sdcard/GAMES", 0775);
        mkdir("/sdcard/APPS", 0775);
        return ESP_OK;
    }

    // Clamp partition to MBR 32-bit LBA max (~2 TB)
    const uint32_t part_start = 8192; // 4 MiB aligned (optimal for SDXC erase blocks)
    uint64_t usable = (total_sectors > 0xFFFFFF00ULL) ? 0xFFFFFF00ULL : total_sectors;
    uint32_t part_sectors = (uint32_t)(usable - part_start);

    // Select FAT32 cluster size (power-of-2 sectors, 1..128)
    uint32_t sec_per_clus = 64; // 32 KB default
    if (part_sectors <= 4194304U) {
        sec_per_clus = 8;       // <= 2 GB: 4 KB clusters
    } else if (part_sectors <= 16777216U) {
        sec_per_clus = 16;      // <= 8 GB: 8 KB clusters
    } else if (part_sectors <= 67108864U) {
        sec_per_clus = 64;      // <= 32 GB: 32 KB clusters
    } else {
        sec_per_clus = 128;     // > 32 GB (64GB~2TB): 64 KB clusters (valid FAT32, 2x smaller FAT!)
    }

    uint32_t rsvd_sec = 32;
    const uint32_t num_fats = 2;
    uint32_t fat_sec = 0;
    uint32_t total_clusters = 0;

    while (1) {
        rsvd_sec = 32;
        uint32_t est_clst = (part_sectors - rsvd_sec) / sec_per_clus;
        fat_sec = (uint32_t)((((uint64_t)est_clst + 2ULL) * 4ULL + 511ULL) / 512ULL);
        uint32_t data_rel = rsvd_sec + num_fats * fat_sec;
        uint32_t rem = data_rel % sec_per_clus;
        if (rem != 0) {
            rsvd_sec += (sec_per_clus - rem);
            data_rel = rsvd_sec + num_fats * fat_sec;
        }
        total_clusters = (part_sectors - data_rel) / sec_per_clus;
        if (total_clusters >= 65526U || sec_per_clus == 1) {
            break;
        }
        sec_per_clus >>= 1;
    }

    // Allocate DMA-capable internal RAM buffer so SDMMC uses fast multi-sector CMD25 DMA bursts!
    size_t buf_sectors = 64; // 32 KB DMA burst
    uint8_t *buf = heap_caps_calloc(1, buf_sectors * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) {
        buf_sectors = 32;
        buf = heap_caps_calloc(1, buf_sectors * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (!buf) {
        buf_sectors = 8;
        buf = heap_caps_calloc(1, buf_sectors * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (!buf) {
        host.deinit();
        free(card);
        s_status = SD_STATUS_BAD_FS;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "FAT32 layout: start=%lu len=%lu spc=%lu rsvd=%lu fat=%lu clst=%lu burst=%u",
             (unsigned long)part_start, (unsigned long)part_sectors,
             (unsigned long)sec_per_clus, (unsigned long)rsvd_sec,
             (unsigned long)fat_sec, (unsigned long)total_clusters,
             (unsigned)buf_sectors);

    // 1. Wipe potential stale GPT header/table (sectors 1..33)
    memset(buf, 0, buf_sectors * 512);
    size_t gpt_wipe = (33 <= buf_sectors) ? 33 : buf_sectors;
    err = sdmmc_write_sectors(card, buf, 1, gpt_wipe);
    if (err != ESP_OK) goto fmt_fail;

    // 2. Write MBR (sector 0) with single FAT32 LBA (0x0C) partition
    memset(buf, 0, 512);
    uint8_t *pte = buf + 446;
    pte[0] = 0x00;
    pte[1] = 0xFE; pte[2] = 0xFF; pte[3] = 0xFF;
    pte[4] = 0x0C; // FAT32 LBA
    pte[5] = 0xFE; pte[6] = 0xFF; pte[7] = 0xFF;
    put_le32(pte + 8, part_start);
    put_le32(pte + 12, part_sectors);
    buf[510] = 0x55;
    buf[511] = 0xAA;
    err = sdmmc_write_sectors(card, buf, 0, 1);
    if (err != ESP_OK) goto fmt_fail;

    // 3. Zero reserved area (part_start .. part_start + rsvd_sec - 1)
    memset(buf, 0, buf_sectors * 512);
    for (uint32_t s = 0; s < rsvd_sec; ) {
        size_t n = (rsvd_sec - s > buf_sectors) ? buf_sectors : (rsvd_sec - s);
        err = sdmmc_write_sectors(card, buf, part_start + s, n);
        if (err != ESP_OK) goto fmt_fail;
        s += (uint32_t)n;
    }

    // 4. Write FAT32 VBR (part_start + 0) & Backup VBR (part_start + 6)
    memset(buf, 0, 512);
    buf[0] = 0xEB; buf[1] = 0x58; buf[2] = 0x90;
    memcpy(buf + 3, "MSDOS5.0", 8);
    put_le16(buf + 11, 512);
    buf[13] = (uint8_t)sec_per_clus;
    put_le16(buf + 14, (uint16_t)rsvd_sec);
    buf[16] = (uint8_t)num_fats;
    put_le16(buf + 17, 0);
    put_le16(buf + 19, 0);
    buf[21] = 0xF8;
    put_le16(buf + 22, 0);
    put_le16(buf + 24, 63);
    put_le16(buf + 26, 255);
    put_le32(buf + 28, part_start);
    put_le32(buf + 32, part_sectors);
    put_le32(buf + 36, fat_sec);
    put_le16(buf + 40, 0);
    put_le16(buf + 42, 0);
    put_le32(buf + 44, 2); // Root dir cluster = 2
    put_le16(buf + 48, 1); // FSINFO sector = 1
    put_le16(buf + 50, 6); // Backup VBR sector = 6
    buf[64] = 0x80;
    buf[66] = 0x29;
    put_le32(buf + 67, (uint32_t)(esp_timer_get_time() ^ 0x4D423533ULL));
    memcpy(buf + 71, "MAGICBOX   ", 11);
    memcpy(buf + 82, "FAT32   ", 8);
    buf[510] = 0x55;
    buf[511] = 0xAA;
    err = sdmmc_write_sectors(card, buf, part_start + 0, 1);
    if (err != ESP_OK) goto fmt_fail;
    err = sdmmc_write_sectors(card, buf, part_start + 6, 1);
    if (err != ESP_OK) goto fmt_fail;

    // 5. Write FSINFO (part_start + 1) & Backup FSINFO (part_start + 7)
    memset(buf, 0, 512);
    put_le32(buf + 0, 0x41615252U);
    put_le32(buf + 484, 0x61417272U);
    put_le32(buf + 488, total_clusters - 1);
    put_le32(buf + 492, 3);
    buf[510] = 0x55;
    buf[511] = 0xAA;
    err = sdmmc_write_sectors(card, buf, part_start + 1, 1);
    if (err != ESP_OK) goto fmt_fail;
    err = sdmmc_write_sectors(card, buf, part_start + 7, 1);
    if (err != ESP_OK) goto fmt_fail;

    // 6. Initialize FAT1, FAT2, and Root Directory Cluster 2 with fast DMA bursts + progress bar
    uint32_t total_work = num_fats * fat_sec + sec_per_clus;
    uint32_t done_work = 0;
    int last_pct = 5;
    uint32_t burst_cnt = 0;
    if (cb) cb("正在格式化内存卡为 FAT32...", 10);

    memset(buf, 0, buf_sectors * 512);
    uint32_t cur_lba = part_start + rsvd_sec;
    for (uint32_t f = 0; f < num_fats; f++) {
        put_le32(buf + 0, 0x0FFFFFF8U); // FAT[0] media
        put_le32(buf + 4, 0x0FFFFFFFU); // FAT[1] EOC
        put_le32(buf + 8, 0x0FFFFFFFU); // FAT[2] root directory EOC
        uint32_t rem = fat_sec;
        bool first_chunk = true;
        while (rem > 0) {
            size_t n = (rem > buf_sectors) ? buf_sectors : rem;
            err = sdmmc_write_sectors(card, buf, cur_lba, n);
            if (err != ESP_OK) goto fmt_fail;
            if (first_chunk) {
                memset(buf, 0, 16);
                first_chunk = false;
            }
            cur_lba += (uint32_t)n;
            rem -= (uint32_t)n;
            done_work += (uint32_t)n;
            burst_cnt++;
            if ((burst_cnt & 3U) == 0) {
                vTaskDelay(1);
            }
            int pct = 10 + (int)(((uint64_t)done_work * 84ULL) / (total_work > 0 ? total_work : 1));
            if (pct >= last_pct + 2 && cb) {
                last_pct = pct;
                cb("正在格式化内存卡为 FAT32...", pct);
            }
        }
    }

    // Zero root directory cluster 2
    for (uint32_t rem = sec_per_clus; rem > 0; ) {
        size_t n = (rem > buf_sectors) ? buf_sectors : rem;
        err = sdmmc_write_sectors(card, buf, cur_lba, n);
        if (err != ESP_OK) goto fmt_fail;
        cur_lba += (uint32_t)n;
        rem -= (uint32_t)n;
    }

    free(buf);
    host.deinit();
    free(card);

    if (cb) cb("正在挂载并初始化目录...", 96);
    err = sd_mount();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Fast format: post-format sd_mount failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Fast FAT32 format complete and mounted OK!");
    return ESP_OK;

fmt_fail:
    ESP_LOGE(TAG, "Fast format write failed: %s", esp_err_to_name(err));
    free(buf);
    host.deinit();
    free(card);
    s_status = SD_STATUS_BAD_FS;
    return err;
}

void sd_unmount(void) {
    if (s_card) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
        s_card = NULL;
    }
}

bool sd_is_mounted(void) {
    return s_card != NULL;
}

sd_status_t sd_get_status(void) {
    return s_status;
}

static bool has_bin_ext(const char *name) {
    size_t len = strlen(name);
    if (len < 5) return false;
    return strcasecmp(name + len - 4, ".bin") == 0;
}

static int cmp_os_entry(const void *a, const void *b) {
    const os_entry_t *ea = (const os_entry_t *)a;
    const os_entry_t *eb = (const os_entry_t *)b;
    return strcasecmp(ea->name, eb->name);
}

int sd_scan_os_list(os_entry_t *out_list, int max_items) {
    if (!s_card || !out_list || max_items <= 0) return 0;

    DIR *dir = opendir(OS_DIR_PATH);
    if (!dir) return 0;

    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < max_items) {
        if (ent->d_name[0] == '.') continue;
        if (!has_bin_ext(ent->d_name)) continue;

        char full_path[300];
        snprintf(full_path, sizeof(full_path), "%s/%.255s", OS_DIR_PATH, ent->d_name);
        struct stat st;
        if (stat(full_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 4096) {
            snprintf(out_list[count].name, MAX_OS_NAME, "%.*s", MAX_OS_NAME - 1, ent->d_name);
            out_list[count].size_bytes = (uint32_t)st.st_size;
            count++;
        }
    }
    closedir(dir);

    if (count > 1) {
        qsort(out_list, count, sizeof(os_entry_t), cmp_os_entry);
    }
    return count;
}

bool sd_read_active_os(char *out_name, size_t max_len) {
    if (!out_name || max_len == 0) return false;
    out_name[0] = '\0';
    FILE *f = fopen(ACTIVE_OS_FILE, "r");
    if (!f) return false;
    if (fgets(out_name, (int)max_len, f)) {
        size_t len = strlen(out_name);
        while (len > 0 && (out_name[len - 1] == '\r' || out_name[len - 1] == '\n')) {
            out_name[--len] = '\0';
        }
        fclose(f);
        return len > 0;
    }
    fclose(f);
    return false;
}

void sd_write_active_os(const char *name) {
    if (!name) return;
    FILE *f = fopen(ACTIVE_OS_FILE, "w");
    if (f) {
        fprintf(f, "%s\n", name);
        fclose(f);
    }
}

static const char *strip_num_prefix(const char *name) {
    const char *p = name;
    while (*p >= '0' && *p <= '9') p++;
    if (p > name && (*p == '_' || *p == '-' || *p == ' ' || *p == '.')) {
        while (*p == '_' || *p == '-' || *p == ' ' || *p == '.') p++;
        if (*p != '\0' && strcasecmp(p, "bin") != 0 && strcasecmp(p, ".bin") != 0) {
            return p;
        }
    }
    return name;
}

static void favorites_rewrite_after_change(const char *deleted_name,
                                           char (*old_names)[MAX_OS_NAME],
                                           char (*new_names)[MAX_OS_NAME],
                                           int map_count) {
    char (*favs)[MAX_OS_NAME] = calloc(MAX_OS_ITEMS, MAX_OS_NAME);
    if (!favs) return;
    int fcnt = sd_fav_load(favs, MAX_OS_ITEMS);
    if (fcnt <= 0) {
        free(favs);
        return;
    }

    FILE *f = fopen(FAVORITES_FILE, "w");
    if (f) {
        for (int i = 0; i < fcnt; i++) {
            if (deleted_name && deleted_name[0] && strcasecmp(favs[i], deleted_name) == 0) {
                continue;
            }
            const char *out_name = favs[i];
            for (int j = 0; j < map_count; j++) {
                if (strcasecmp(favs[i], old_names[j]) == 0) {
                    out_name = new_names[j];
                    break;
                }
            }
            fprintf(f, "%s\n", out_name);
        }
        fclose(f);
    }
    free(favs);
}

static void history_rewrite_after_change(const char *deleted_name,
                                         char (*old_names)[MAX_OS_NAME],
                                         char (*new_names)[MAX_OS_NAME],
                                         int map_count) {
    history_entry_t *hist = calloc(MAX_HISTORY_ITEMS, sizeof(history_entry_t));
    if (!hist) return;
    int hcnt = sd_history_load(hist, MAX_HISTORY_ITEMS);
    if (hcnt <= 0) {
        free(hist);
        return;
    }

    FILE *f = fopen(HISTORY_FILE, "w");
    if (!f) {
        free(hist);
        return;
    }

    for (int i = 0; i < hcnt; i++) {
        if (deleted_name && deleted_name[0] && strcasecmp(hist[i].name, deleted_name) == 0) {
            continue;
        }
        const char *out_name = hist[i].name;
        for (int j = 0; j < map_count; j++) {
            if (strcasecmp(hist[i].name, old_names[j]) == 0) {
                out_name = new_names[j];
                break;
            }
        }
        fprintf(f, "%s|%s\n", hist[i].action[0] ? hist[i].action : "LAUNCH", out_name);
    }
    fclose(f);
    free(hist);
}

void sd_renumber_os_list(void) {
    if (!s_card) return;

    os_entry_t *list = calloc(MAX_OS_ITEMS, sizeof(os_entry_t));
    char (*new_names)[MAX_OS_NAME] = calloc(MAX_OS_ITEMS, MAX_OS_NAME);
    char (*old_names)[MAX_OS_NAME] = calloc(MAX_OS_ITEMS, MAX_OS_NAME);
    if (!list || !new_names || !old_names) {
        free(list);
        free(new_names);
        free(old_names);
        return;
    }

    int count = sd_scan_os_list(list, MAX_OS_ITEMS);
    bool any_change = false;
    for (int i = 0; i < count; i++) {
        snprintf(old_names[i], MAX_OS_NAME, "%.95s", list[i].name);
        const char *base = strip_num_prefix(list[i].name);
        snprintf(new_names[i], MAX_OS_NAME, "%02u_%.80s", (unsigned)((i + 1) % 100), base);
        if (strcmp(old_names[i], new_names[i]) != 0) {
            any_change = true;
        }
    }

    if (any_change) {
        static char p1[256], p2[256];
        // Pass 1: move changed files to safe non-dot temp names (avoids FATFS leading-dot rejection!)
        for (int i = 0; i < count; i++) {
            if (strcmp(old_names[i], new_names[i]) == 0) continue;
            snprintf(p1, sizeof(p1), "%s/%.95s", OS_DIR_PATH, old_names[i]);
            snprintf(p2, sizeof(p2), "%s/REN_%02d.TMP", OS_DIR_PATH, i + 1);
            remove(p2);
            if (rename(p1, p2) != 0) {
                ESP_LOGW(TAG, "rename pass1 failed: %s -> %s", p1, p2);
            }

            snprintf(p1, sizeof(p1), "%s/%.95s.nvs", NVS_DIR_PATH, old_names[i]);
            snprintf(p2, sizeof(p2), "%s/REN_%02d.TMP", NVS_DIR_PATH, i + 1);
            remove(p2);
            rename(p1, p2);
        }

        // Pass 2: move temporary files to final sequential names
        for (int i = 0; i < count; i++) {
            if (strcmp(old_names[i], new_names[i]) == 0) continue;
            snprintf(p1, sizeof(p1), "%s/REN_%02d.TMP", OS_DIR_PATH, i + 1);
            snprintf(p2, sizeof(p2), "%s/%.95s", OS_DIR_PATH, new_names[i]);
            if (rename(p1, p2) != 0) {
                ESP_LOGW(TAG, "rename pass2 failed: %s -> %s", p1, p2);
            }

            snprintf(p1, sizeof(p1), "%s/REN_%02d.TMP", NVS_DIR_PATH, i + 1);
            snprintf(p2, sizeof(p2), "%s/%.95s.nvs", NVS_DIR_PATH, new_names[i]);
            rename(p1, p2);
        }

        // Update .active_os if it was renamed
        char active[MAX_OS_NAME] = {0};
        if (sd_read_active_os(active, sizeof(active))) {
            for (int i = 0; i < count; i++) {
                if (strcasecmp(active, old_names[i]) == 0 && strcmp(old_names[i], new_names[i]) != 0) {
                    sd_write_active_os(new_names[i]);
                    break;
                }
            }
        }

        // Update .history and .favorites references to renamed files
        history_rewrite_after_change(NULL, old_names, new_names, count);
        favorites_rewrite_after_change(NULL, old_names, new_names, count);
    }

    free(list);
    free(new_names);
    free(old_names);
}

bool sd_delete_os(const char *name) {
    if (!s_card || !name || !name[0]) return false;
    char path[300];
    snprintf(path, sizeof(path), "%s/%.95s", OS_DIR_PATH, name);
    if (remove(path) != 0) {
        return false;
    }
    // Also remove its paired NVS backup if present
    snprintf(path, sizeof(path), "%s/%.95s.nvs", NVS_DIR_PATH, name);
    remove(path);

    // Clear active OS marker if it pointed to this deleted file
    char active[MAX_OS_NAME] = {0};
    if (sd_read_active_os(active, sizeof(active)) && strcasecmp(active, name) == 0) {
        remove(ACTIVE_OS_FILE);
    }

    // Remove deleted entry from history & favorites, then renumber remaining OS files sequentially
    history_rewrite_after_change(name, NULL, NULL, 0);
    favorites_rewrite_after_change(name, NULL, NULL, 0);
    sd_renumber_os_list();
    return true;
}

bool sd_get_space_info(uint64_t *used_bytes, uint64_t *free_bytes, uint64_t *total_bytes) {
    if (!s_card) return false;
    FATFS *fs = NULL;
    DWORD fre_clust = 0;
    if (f_getfree("0:", &fre_clust, &fs) != FR_OK || !fs) {
        return false;
    }
    uint64_t sec_size = 512;
#if FF_MAX_SS != FF_MIN_SS
    sec_size = fs->ssize;
#endif
    uint64_t total_sect = (uint64_t)(fs->n_fatent - 2) * (uint64_t)fs->csize;
    uint64_t free_sect = (uint64_t)fre_clust * (uint64_t)fs->csize;
    uint64_t tot = total_sect * sec_size;
    uint64_t fre = free_sect * sec_size;
    if (total_bytes) *total_bytes = tot;
    if (free_bytes)  *free_bytes  = fre;
    if (used_bytes)  *used_bytes  = (tot >= fre) ? (tot - fre) : 0;
    return true;
}

int sd_history_load(history_entry_t *out_list, int max_items) {
    if (!s_card || !out_list || max_items <= 0) return 0;
    FILE *f = fopen(HISTORY_FILE, "r");
    if (!f) return 0;

    int count = 0;
    char line[144];
    while (fgets(line, sizeof(line), f) && count < max_items) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        char *bar = strchr(line, '|');
        if (bar) {
            *bar = '\0';
            snprintf(out_list[count].action, sizeof(out_list[count].action), "%.15s", line);
            snprintf(out_list[count].name, sizeof(out_list[count].name), "%.95s", bar + 1);
        } else {
            snprintf(out_list[count].action, sizeof(out_list[count].action), "LAUNCH");
            snprintf(out_list[count].name, sizeof(out_list[count].name), "%.95s", line);
        }
        if (out_list[count].name[0]) count++;
    }
    fclose(f);
    return count;
}

void sd_history_record(const char *name, const char *action) {
    if (!s_card || !name || !name[0]) return;
    history_entry_t *old = calloc(MAX_HISTORY_ITEMS, sizeof(history_entry_t));
    if (!old) return;
    int old_cnt = sd_history_load(old, MAX_HISTORY_ITEMS);

    FILE *f = fopen(HISTORY_FILE, "w");
    if (!f) {
        free(old);
        return;
    }

    fprintf(f, "%s|%s\n", (action && action[0]) ? action : "LAUNCH", name);
    int written = 1;
    for (int i = 0; i < old_cnt && written < MAX_HISTORY_ITEMS; i++) {
        if (strcasecmp(old[i].name, name) == 0) continue;
        fprintf(f, "%s|%s\n", old[i].action[0] ? old[i].action : "LAUNCH", old[i].name);
        written++;
    }
    fclose(f);
    free(old);
}

int sd_fav_load(char out_names[][MAX_OS_NAME], int max_items) {
    if (!s_card || !out_names || max_items <= 0) return 0;
    FILE *f = fopen(FAVORITES_FILE, "r");
    if (!f) return 0;

    int count = 0;
    char line[128];
    while (fgets(line, sizeof(line), f) && count < max_items) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        snprintf(out_names[count], MAX_OS_NAME, "%.95s", line);
        count++;
    }
    fclose(f);
    return count;
}

bool sd_fav_contains(const char *name) {
    if (!s_card || !name || !name[0]) return false;
    char (*favs)[MAX_OS_NAME] = calloc(MAX_OS_ITEMS, MAX_OS_NAME);
    if (!favs) return false;
    int cnt = sd_fav_load(favs, MAX_OS_ITEMS);
    bool found = false;
    for (int i = 0; i < cnt; i++) {
        if (strcasecmp(favs[i], name) == 0) {
            found = true;
            break;
        }
    }
    free(favs);
    return found;
}

bool sd_fav_toggle(const char *name) {
    if (!s_card || !name || !name[0]) return false;
    char (*favs)[MAX_OS_NAME] = calloc(MAX_OS_ITEMS, MAX_OS_NAME);
    if (!favs) return false;
    int cnt = sd_fav_load(favs, MAX_OS_ITEMS);

    bool existed = false;
    for (int i = 0; i < cnt; i++) {
        if (strcasecmp(favs[i], name) == 0) {
            existed = true;
            break;
        }
    }

    FILE *f = fopen(FAVORITES_FILE, "w");
    if (f) {
        if (existed) {
            for (int i = 0; i < cnt; i++) {
                if (strcasecmp(favs[i], name) == 0) continue;
                fprintf(f, "%s\n", favs[i]);
            }
        } else {
            fprintf(f, "%s\n", name);
            int written = 1;
            for (int i = 0; i < cnt && written < MAX_OS_ITEMS; i++) {
                fprintf(f, "%s\n", favs[i]);
                written++;
            }
        }
        fclose(f);
    }

    free(favs);
    return !existed;
}
