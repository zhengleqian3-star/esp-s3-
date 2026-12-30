#include "tf_fast_format.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"

static const char *TAG = "tf_fast_fmt";

#define TF_PIN_CLK GPIO_NUM_45
#define TF_PIN_CMD GPIO_NUM_47
#define TF_PIN_D0  GPIO_NUM_21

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

static void init_slot_cfg(sdmmc_host_t *host, sdmmc_slot_config_t *slot) {
    *host = (sdmmc_host_t)SDMMC_HOST_DEFAULT();
    host->max_freq_khz = SDMMC_FREQ_DEFAULT;

    *slot = (sdmmc_slot_config_t)SDMMC_SLOT_CONFIG_DEFAULT();
    slot->width = 1;
    slot->clk = TF_PIN_CLK;
    slot->cmd = TF_PIN_CMD;
    slot->d0 = TF_PIN_D0;
    slot->d1 = GPIO_NUM_NC;
    slot->d2 = GPIO_NUM_NC;
    slot->d3 = GPIO_NUM_NC;
    slot->cd = GPIO_NUM_NC;
    slot->wp = GPIO_NUM_NC;
    slot->flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
}

static void ensure_standard_dirs(const char *mount_point) {
    char p[128];
    snprintf(p, sizeof(p), "%s/OS", mount_point);      mkdir(p, 0775);
    snprintf(p, sizeof(p), "%s/OS/.nvs", mount_point); mkdir(p, 0775);
    snprintf(p, sizeof(p), "%s/GAMES", mount_point);   mkdir(p, 0775);
    snprintf(p, sizeof(p), "%s/APPS", mount_point);    mkdir(p, 0775);
}

tf_mount_result_t tf_sd_mount_checked(const char *mount_point, int max_files, sdmmc_card_t **out_card) {
    if (!mount_point || !out_card) return TF_MOUNT_NO_CARD;
    if (*out_card) return TF_MOUNT_OK;

    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    init_slot_cfg(&host, &slot);

    esp_vfs_fat_sdmmc_mount_config_t cfg = {
        .format_if_mount_failed = false,
        .max_files = (max_files > 0) ? max_files : 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(mount_point, &host, &slot, &cfg, &card);
    if (err != ESP_OK) {
        *out_card = NULL;
        ESP_LOGW(TAG, "SD mount failed (%s) -> %s", esp_err_to_name(err),
                 (err == ESP_FAIL) ? "BAD_FS" : "NO_CARD");
        return (err == ESP_FAIL) ? TF_MOUNT_BAD_FS : TF_MOUNT_NO_CARD;
    }

    *out_card = card;
    ensure_standard_dirs(mount_point);
    return TF_MOUNT_OK;
}

esp_err_t tf_fast_format_fat32(const char *mount_point, int max_files,
                               tf_format_progress_cb_t cb, void *ctx,
                               sdmmc_card_t **out_card) {
    if (!mount_point || !out_card) return ESP_ERR_INVALID_ARG;
    if (*out_card) {
        esp_vfs_fat_sdcard_unmount(mount_point, *out_card);
        *out_card = NULL;
    }

    if (cb) cb("正在识别内存卡...", 4, ctx);

    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    init_slot_cfg(&host, &slot);

    sdmmc_card_t *card = calloc(1, sizeof(sdmmc_card_t));
    if (!card) return ESP_ERR_NO_MEM;

    esp_err_t err = host.init();
    if (err != ESP_OK) {
        free(card);
        return err;
    }
    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err == ESP_OK) {
        err = sdmmc_card_init(&host, card);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdmmc_card_init failed: %s", esp_err_to_name(err));
        host.deinit();
        free(card);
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
        if (cb) cb("正在格式化内存卡...", 40, ctx);
        esp_vfs_fat_sdmmc_mount_config_t mcfg = {
            .format_if_mount_failed = true,
            .max_files = (max_files > 0) ? max_files : 5,
            .allocation_unit_size = 16 * 1024,
        };
        err = esp_vfs_fat_sdmmc_mount(mount_point, &host, &slot, &mcfg, out_card);
        if (err == ESP_OK) {
            ensure_standard_dirs(mount_point);
            if (cb) cb("格式化完成", 100, ctx);
        }
        return err;
    }

    const uint32_t part_start = 8192; // 4 MiB aligned
    uint64_t usable = (total_sectors > 0xFFFFFF00ULL) ? 0xFFFFFF00ULL : total_sectors;
    uint32_t part_sectors = (uint32_t)(usable - part_start);

    uint32_t sec_per_clus = 64;
    if (part_sectors <= 4194304U) {
        sec_per_clus = 8;
    } else if (part_sectors <= 16777216U) {
        sec_per_clus = 16;
    } else if (part_sectors <= 67108864U) {
        sec_per_clus = 64;
    } else {
        sec_per_clus = 128; // > 32 GB: 64 KB clusters (valid FAT32, 2x smaller FAT!)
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
        if (total_clusters >= 65526U || sec_per_clus == 1) break;
        sec_per_clus >>= 1;
    }

    size_t buf_sectors = 64; // 32 KB internal DMA burst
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
        return ESP_ERR_NO_MEM;
    }

    // 1. Wipe potential stale GPT header/table (sectors 1..33)
    memset(buf, 0, buf_sectors * 512);
    size_t gpt_wipe = (33 <= buf_sectors) ? 33 : buf_sectors;
    err = sdmmc_write_sectors(card, buf, 1, gpt_wipe);
    if (err != ESP_OK) goto fail;

    // 2. Write MBR (sector 0)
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
    if (err != ESP_OK) goto fail;

    // 3. Zero reserved area
    memset(buf, 0, buf_sectors * 512);
    for (uint32_t s = 0; s < rsvd_sec; ) {
        size_t n = (rsvd_sec - s > buf_sectors) ? buf_sectors : (rsvd_sec - s);
        err = sdmmc_write_sectors(card, buf, part_start + s, n);
        if (err != ESP_OK) goto fail;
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
    buf[21] = 0xF8;
    put_le16(buf + 24, 63);
    put_le16(buf + 26, 255);
    put_le32(buf + 28, part_start);
    put_le32(buf + 32, part_sectors);
    put_le32(buf + 36, fat_sec);
    put_le32(buf + 44, 2);
    put_le16(buf + 48, 1);
    put_le16(buf + 50, 6);
    buf[64] = 0x80;
    buf[66] = 0x29;
    put_le32(buf + 67, (uint32_t)(esp_timer_get_time() ^ 0x4D423533ULL));
    memcpy(buf + 71, "MAGICBOX   ", 11);
    memcpy(buf + 82, "FAT32   ", 8);
    buf[510] = 0x55;
    buf[511] = 0xAA;
    err = sdmmc_write_sectors(card, buf, part_start + 0, 1);
    if (err != ESP_OK) goto fail;
    err = sdmmc_write_sectors(card, buf, part_start + 6, 1);
    if (err != ESP_OK) goto fail;

    // 5. Write FSINFO (+1) & Backup FSINFO (+7)
    memset(buf, 0, 512);
    put_le32(buf + 0, 0x41615252U);
    put_le32(buf + 484, 0x61417272U);
    put_le32(buf + 488, total_clusters - 1);
    put_le32(buf + 492, 3);
    buf[510] = 0x55;
    buf[511] = 0xAA;
    err = sdmmc_write_sectors(card, buf, part_start + 1, 1);
    if (err != ESP_OK) goto fail;
    err = sdmmc_write_sectors(card, buf, part_start + 7, 1);
    if (err != ESP_OK) goto fail;

    // 6. Initialize FAT1, FAT2, and Root Directory Cluster 2 via DMA bursts
    uint32_t total_work = num_fats * fat_sec + sec_per_clus;
    uint32_t done_work = 0;
    int last_pct = 5;
    uint32_t burst_cnt = 0;
    if (cb) cb("正在格式化 FAT32...", 10, ctx);

    memset(buf, 0, buf_sectors * 512);
    uint32_t cur_lba = part_start + rsvd_sec;
    for (uint32_t f = 0; f < num_fats; f++) {
        put_le32(buf + 0, 0x0FFFFFF8U);
        put_le32(buf + 4, 0x0FFFFFFFU);
        put_le32(buf + 8, 0x0FFFFFFFU);
        uint32_t rem = fat_sec;
        bool first_chunk = true;
        while (rem > 0) {
            size_t n = (rem > buf_sectors) ? buf_sectors : rem;
            err = sdmmc_write_sectors(card, buf, cur_lba, n);
            if (err != ESP_OK) goto fail;
            if (first_chunk) {
                memset(buf, 0, 16);
                first_chunk = false;
            }
            cur_lba += (uint32_t)n;
            rem -= (uint32_t)n;
            done_work += (uint32_t)n;
            burst_cnt++;
            if ((burst_cnt & 3U) == 0) vTaskDelay(1);
            int pct = 10 + (int)(((uint64_t)done_work * 84ULL) / (total_work > 0 ? total_work : 1));
            if (pct >= last_pct + 2 && cb) {
                last_pct = pct;
                cb("正在格式化 FAT32...", pct, ctx);
            }
        }
    }

    for (uint32_t rem = sec_per_clus; rem > 0; ) {
        size_t n = (rem > buf_sectors) ? buf_sectors : rem;
        err = sdmmc_write_sectors(card, buf, cur_lba, n);
        if (err != ESP_OK) goto fail;
        cur_lba += (uint32_t)n;
        rem -= (uint32_t)n;
    }

    free(buf);
    host.deinit();
    free(card);

    if (cb) cb("正在挂载新卡...", 96, ctx);
    if (tf_sd_mount_checked(mount_point, max_files, out_card) != TF_MOUNT_OK) {
        return ESP_FAIL;
    }
    if (cb) cb("格式化完成", 100, ctx);
    return ESP_OK;

fail:
    free(buf);
    host.deinit();
    free(card);
    return err;
}

esp_err_t tf_backup_running_os_if_empty(const char *mount_point,
                                        tf_format_progress_cb_t cb, void *ctx,
                                        char *out_filename, size_t out_len) {
    if (!mount_point) return ESP_ERR_INVALID_ARG;
    char os_dir[128];
    snprintf(os_dir, sizeof(os_dir), "%s/OS", mount_point);
    ensure_standard_dirs(mount_point);

    // Check if /OS already has any .bin
    DIR *d = opendir(os_dir);
    if (d) {
        struct dirent *de;
        bool has_bin = false;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            size_t len = strlen(de->d_name);
            if (len > 4 && strcasecmp(de->d_name + len - 4, ".bin") == 0) {
                has_bin = true;
                break;
            }
        }
        closedir(d);
        if (has_bin) return ESP_OK;
    }

    const esp_partition_t *ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    if (!ota0) return ESP_ERR_NOT_FOUND;

    char fname[64] = "01_CurrentOS.bin";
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
        if (clean[0]) snprintf(fname, sizeof(fname), "01_%s.bin", clean);
    }
    if (out_filename && out_len > 0) snprintf(out_filename, out_len, "%s", fname);

    esp_partition_pos_t pos = { .offset = ota0->address, .size = ota0->size };
    esp_image_metadata_t meta;
    memset(&meta, 0, sizeof(meta));
    esp_err_t err = esp_image_get_metadata(&pos, &meta);
    if (err != ESP_OK || meta.image_len == 0 || meta.image_len > ota0->size) {
        return ESP_ERR_INVALID_STATE;
    }

    char dst[192];
    snprintf(dst, sizeof(dst), "%s/%s", os_dir, fname);
    FILE *f = fopen(dst, "wb");
    if (!f) return ESP_FAIL;

    const size_t chunk_sz = 32 * 1024;
    uint8_t *buf = heap_caps_malloc(chunk_sz, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) buf = heap_caps_malloc(chunk_sz, MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        remove(dst);
        return ESP_ERR_NO_MEM;
    }

    uint32_t total = meta.image_len;
    uint32_t done = 0;
    int last_pct = -1;
    while (done < total) {
        uint32_t n = (total - done > chunk_sz) ? chunk_sz : (total - done);
        err = esp_partition_read(ota0, done, buf, n);
        if (err != ESP_OK || fwrite(buf, 1, n, f) != n) {
            err = (err == ESP_OK) ? ESP_FAIL : err;
            break;
        }
        done += n;
        int pct = (int)(((uint64_t)done * 100ULL) / total);
        if (pct >= last_pct + 5 && cb) {
            last_pct = pct;
            cb("正在备份当前系统...", pct, ctx);
        }
        vTaskDelay(1);
    }

    free(buf);
    fclose(f);
    if (err != ESP_OK) {
        remove(dst);
        return err;
    }

    char act[160];
    snprintf(act, sizeof(act), "%s/.active_os", os_dir);
    FILE *af = fopen(act, "w");
    if (af) {
        fprintf(af, "%s\n", fname);
        fclose(af);
    }
    if (cb) cb("系统备份完成", 100, ctx);
    return ESP_OK;
}

static StaticSemaphore_t s_shared_mtx_buf;
static SemaphoreHandle_t s_shared_mtx = NULL;
static sdmmc_card_t *s_shared_card = NULL;
static portMUX_TYPE s_shared_init_mux = portMUX_INITIALIZER_UNLOCKED;

static SemaphoreHandle_t shared_lock(void) {
    portENTER_CRITICAL(&s_shared_init_mux);
    if (!s_shared_mtx) s_shared_mtx = xSemaphoreCreateRecursiveMutexStatic(&s_shared_mtx_buf);
    SemaphoreHandle_t m = s_shared_mtx;
    portEXIT_CRITICAL(&s_shared_init_mux);
    return m;
}

tf_mount_result_t tf_shared_mount(const char *mount_point, int max_files, bool probe_existing) {
    SemaphoreHandle_t m = shared_lock();
    xSemaphoreTakeRecursive(m, portMAX_DELAY);
    if (s_shared_card) {
        if (!probe_existing || sdmmc_get_status(s_shared_card) == ESP_OK) {
            xSemaphoreGiveRecursive(m);
            return TF_MOUNT_OK;
        }
        esp_vfs_fat_sdcard_unmount(mount_point, s_shared_card);
        s_shared_card = NULL;
    }
    tf_mount_result_t r = tf_sd_mount_checked(mount_point, max_files, &s_shared_card);
    if (r != TF_MOUNT_OK) s_shared_card = NULL;
    xSemaphoreGiveRecursive(m);
    return r;
}

void tf_shared_unmount(const char *mount_point) {
    SemaphoreHandle_t m = shared_lock();
    xSemaphoreTakeRecursive(m, portMAX_DELAY);
    if (s_shared_card) {
        esp_vfs_fat_sdcard_unmount(mount_point, s_shared_card);
        s_shared_card = NULL;
    }
    xSemaphoreGiveRecursive(m);
}

sdmmc_card_t *tf_shared_card(void) {
    return s_shared_card;
}

esp_err_t tf_shared_format(const char *mount_point, int max_files,
                           tf_format_progress_cb_t cb, void *ctx) {
    SemaphoreHandle_t m = shared_lock();
    xSemaphoreTakeRecursive(m, portMAX_DELAY);
    if (s_shared_card) {
        esp_vfs_fat_sdcard_unmount(mount_point, s_shared_card);
        s_shared_card = NULL;
    }
    esp_err_t err = tf_fast_format_fat32(mount_point, max_files, cb, ctx, &s_shared_card);
    if (err != ESP_OK) s_shared_card = NULL;
    xSemaphoreGiveRecursive(m);
    return err;
}

void tf_format_os_display_name(const char *filename, char *out, size_t out_len) {
    if (!filename || !out || out_len == 0) return;
    char base[96];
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
