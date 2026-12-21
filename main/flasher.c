#include "flasher.h"
#include "board_pins.h"
#include "sdcard.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_image_format.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_heap_caps.h"

static const char *TAG = "flasher";
#define CHUNK_SIZE (32 * 1024)

static const esp_partition_t *get_ota0(void) {
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
}

static const esp_partition_t *get_nvs(void) {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
}

// Strip optional leading "NN_" numeric prefix and trailing ".bin" so NVS backups
// survive OS renumbering / deletions (e.g. 04_PassportOS.bin & 01_PassportOS.bin -> "PassportOS").
static void extract_os_core_key(const char *os_name, char *out, size_t out_len) {
    if (!os_name || !out || out_len == 0) return;
    const char *core = os_name;
    if (os_name[0] >= '0' && os_name[0] <= '9' &&
        os_name[1] >= '0' && os_name[1] <= '9' &&
        os_name[2] == '_') {
        core = os_name + 3;
    }
    snprintf(out, out_len, "%s", core);
    size_t len = strlen(out);
    if (len > 4 && strcasecmp(out + len - 4, ".bin") == 0) {
        out[len - 4] = '\0';
    }
}

static bool find_legacy_nvs_backup(const char *core_key, char *out_path, size_t out_len) {
    DIR *d = opendir(NVS_DIR_PATH);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        size_t n = strlen(e->d_name);
        if (n <= 4 || strcasecmp(e->d_name + n - 4, ".nvs") != 0) continue;
        char stem[MAX_OS_NAME];
        size_t copy_len = (n - 4 < sizeof(stem) - 1) ? (n - 4) : (sizeof(stem) - 1);
        memcpy(stem, e->d_name, copy_len);
        stem[copy_len] = '\0';
        char k[MAX_OS_NAME];
        extract_os_core_key(stem, k, sizeof(k));
        if (strcasecmp(k, core_key) == 0) {
            snprintf(out_path, out_len, "%s/%.180s", NVS_DIR_PATH, e->d_name);
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static void backup_nvs_to_sd(const char *os_name) {
    if (!os_name || !os_name[0]) return;
    const esp_partition_t *nvs = get_nvs();
    if (!nvs) return;

    char key[MAX_OS_NAME];
    extract_os_core_key(os_name, key, sizeof(key));
    char path[256];
    snprintf(path, sizeof(path), "%s/%.180s.nvs", NVS_DIR_PATH, key);
    uint8_t *buf = malloc(nvs->size);
    if (!buf) return;

    if (esp_partition_read(nvs, 0, buf, nvs->size) == ESP_OK) {
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(buf, 1, nvs->size, f);
            fclose(f);
            ESP_LOGI(TAG, "Backed up NVS -> %s (%lu B)", path, (unsigned long)nvs->size);
        }
    }
    free(buf);
}

static void restore_or_clean_nvs(const char *new_os_name, const char *prev_os_name) {
    if (!new_os_name || !new_os_name[0]) return;
    char new_key[MAX_OS_NAME], prev_key[MAX_OS_NAME] = {0};
    extract_os_core_key(new_os_name, new_key, sizeof(new_key));
    if (prev_os_name && prev_os_name[0]) {
        extract_os_core_key(prev_os_name, prev_key, sizeof(prev_key));
        if (strcasecmp(new_key, prev_key) == 0) {
            // Same OS (even if renumbered): keep existing NVS untouched and refresh canonical backup
            backup_nvs_to_sd(new_os_name);
            return;
        }
    }

    const esp_partition_t *nvs = get_nvs();
    if (!nvs) return;

    char path[256];
    snprintf(path, sizeof(path), "%s/%.180s.nvs", NVS_DIR_PATH, new_key);
    FILE *f = fopen(path, "rb");
    bool migrated = false;
    if (!f) {
        char legacy[256];
        if (find_legacy_nvs_backup(new_key, legacy, sizeof(legacy))) {
            f = fopen(legacy, "rb");
            migrated = (f != NULL);
            if (migrated) ESP_LOGI(TAG, "Migrating legacy NVS %s -> %s", legacy, path);
        }
    }
    if (f) {
        uint8_t *buf = malloc(nvs->size);
        if (buf) {
            size_t n = fread(buf, 1, nvs->size, f);
            if (n == nvs->size) {
                if (esp_partition_erase_range(nvs, 0, nvs->size) == ESP_OK) {
                    esp_partition_write(nvs, 0, buf, nvs->size);
                    ESP_LOGI(TAG, "Restored NVS <- %s", path);
                    if (migrated) {
                        FILE *out = fopen(path, "wb");
                        if (out) { fwrite(buf, 1, nvs->size, out); fclose(out); }
                    }
                }
            }
            free(buf);
        }
        fclose(f);
    } else {
        // First time booting this OS: give it a clean NVS (previous OS's NVS is safely backed up)
        esp_partition_erase_range(nvs, 0, nvs->size);
        ESP_LOGI(TAG, "Initialized clean NVS for %s", new_os_name);
    }
}

static bool find_os_file_once(const char *req_name, char *resolved_name, size_t resolved_len, struct stat *out_st) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", OS_DIR_PATH, req_name);
    if (stat(path, out_st) == 0 && S_ISREG(out_st->st_mode) && out_st->st_size >= 4096) {
        snprintf(resolved_name, resolved_len, "%s", req_name);
        return true;
    }

    // Fallback: match case-insensitively or by prefix-free core name (survives renumbering!)
    char req_core[MAX_OS_NAME] = {0};
    extract_os_core_key(req_name, req_core, sizeof(req_core));
    DIR *d = opendir(OS_DIR_PATH);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        size_t n = strlen(e->d_name);
        if (n < 5 || strcasecmp(e->d_name + n - 4, ".bin") != 0) continue;
        char cand_core[MAX_OS_NAME] = {0};
        extract_os_core_key(e->d_name, cand_core, sizeof(cand_core));
        if (strcasecmp(e->d_name, req_name) == 0 ||
            (req_core[0] && strcasecmp(cand_core, req_core) == 0)) {
            snprintf(path, sizeof(path), "%s/%.200s", OS_DIR_PATH, e->d_name);
            if (stat(path, out_st) == 0 && S_ISREG(out_st->st_mode) && out_st->st_size >= 4096) {
                snprintf(resolved_name, resolved_len, "%.95s", e->d_name);
                found = true;
                break;
            }
        }
    }
    closedir(d);
    return found;
}

esp_err_t flasher_switch_os(const char *os_filename,
                            const char *prev_os_filename,
                            flash_progress_cb_t cb,
                            char *err_msg,
                            size_t err_msg_len) {
    const esp_partition_t *ota0 = get_ota0();
    if (!ota0) {
        snprintf(err_msg, err_msg_len, "ota_0 分区缺失");
        return ESP_ERR_NOT_FOUND;
    }

    char resolved_name[MAX_OS_NAME] = {0};
    struct stat st;
    if (!find_os_file_once(os_filename, resolved_name, sizeof(resolved_name), &st)) {
        ESP_LOGW(TAG, "File '%s' stat failed (errno=%d), remounting SD and retrying...", os_filename, errno);
        sd_unmount();
        vTaskDelay(pdMS_TO_TICKS(150));
        if (sd_mount() == ESP_OK) {
            find_os_file_once(os_filename, resolved_name, sizeof(resolved_name), &st);
        }
    }
    if (!resolved_name[0]) {
        ESP_LOGE(TAG, "Cannot locate firmware '%s' under %s (errno=%d)", os_filename, OS_DIR_PATH, errno);
        snprintf(err_msg, err_msg_len, "无法读取固件文件");
        return ESP_ERR_NOT_FOUND;
    }
    if (strcmp(resolved_name, os_filename) != 0) {
        ESP_LOGI(TAG, "Resolved '%s' -> '%s' by core name", os_filename, resolved_name);
        os_filename = resolved_name;
    }
    if ((uint32_t)st.st_size > ota0->size) {
        snprintf(err_msg, err_msg_len, "固件超过 14MB 上限");
        return ESP_ERR_INVALID_SIZE;
    }

    char path[256];
    snprintf(path, sizeof(path), "%s/%s", OS_DIR_PATH, os_filename);
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "fopen('%s') failed errno=%d", path, errno);
        snprintf(err_msg, err_msg_len, "无法读取固件文件");
        return ESP_FAIL;
    }

    // Validate ESP32-S3 single-app image header + esp_app_desc_t magic (0xABCD5432 @ 0x20)
    // BEFORE touching flash! Rejects merged 0x0 images / bootloaders safely.
    uint8_t probe[36] = {0};
    if (fread(probe, 1, sizeof(probe), f) != sizeof(probe)) {
        ESP_LOGE(TAG, "Header read failed on '%s' errno=%d", path, errno);
        fclose(f);
        snprintf(err_msg, err_msg_len, "无法读取固件文件");
        return ESP_FAIL;
    }
    esp_image_header_t hdr;
    memcpy(&hdr, probe, sizeof(hdr));
    if (hdr.magic != ESP_IMAGE_HEADER_MAGIC) {
        fclose(f);
        snprintf(err_msg, err_msg_len, "文件头无效（非ESP固件）");
        return ESP_ERR_INVALID_ARG;
    }
    if (hdr.chip_id != ESP_CHIP_ID_ESP32S3) {
        fclose(f);
        snprintf(err_msg, err_msg_len, "芯片不匹配（非ESP32-S3）");
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t app_magic = 0;
    memcpy(&app_magic, probe + 0x20, sizeof(app_magic));
    if (app_magic != ESP_APP_DESC_MAGIC_WORD) {
        ESP_LOGE(TAG, "Rejected non-app image '%s' (off0x20=0x%08lx != 0x%08lx, merged 0x0 bin?)",
                 os_filename, (unsigned long)app_magic, (unsigned long)ESP_APP_DESC_MAGIC_WORD);
        fclose(f);
        snprintf(err_msg, err_msg_len, "请勿放合并包（非单应用固件）");
        return ESP_ERR_INVALID_ARG;
    }
    fseek(f, 0, SEEK_SET);

    // Step 1: Backup previous OS NVS (compare prefix-free core names)
    if (cb) cb("正在备份原系统设置...", 2);
    if (prev_os_filename && prev_os_filename[0]) {
        char k1[MAX_OS_NAME], k2[MAX_OS_NAME];
        extract_os_core_key(prev_os_filename, k1, sizeof(k1));
        extract_os_core_key(os_filename, k2, sizeof(k2));
        if (strcasecmp(k1, k2) != 0) {
            backup_nvs_to_sd(prev_os_filename);
        }
    }

    // Step 2: Begin OTA write into ota_0
    if (cb) cb("正在擦除系统分区...", 5);
    esp_ota_handle_t ota_handle = 0;
    esp_err_t err = esp_ota_begin(ota0, (size_t)st.st_size, &ota_handle);
    if (err != ESP_OK) {
        fclose(f);
        snprintf(err_msg, err_msg_len, "写入 Flash 失败");
        return err;
    }

    uint8_t *buf = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) buf = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_8BIT);
    if (!buf) {
        esp_ota_abort(ota_handle);
        fclose(f);
        snprintf(err_msg, err_msg_len, "内存不足");
        return ESP_ERR_NO_MEM;
    }

    uint32_t total = (uint32_t)st.st_size;
    uint32_t written = 0;
    int last_pct = -1;

    while (written < total) {
        size_t to_read = (total - written > CHUNK_SIZE) ? CHUNK_SIZE : (total - written);
        size_t n = fread(buf, 1, to_read, f);
        if (n == 0) {
            err = ESP_FAIL;
            snprintf(err_msg, err_msg_len, "读取内存卡出错");
            break;
        }
        err = esp_ota_write(ota_handle, buf, n);
        if (err != ESP_OK) {
            snprintf(err_msg, err_msg_len, "写入 Flash 失败");
            break;
        }
        written += (uint32_t)n;
        int pct = 5 + (int)((written * 88ULL) / total);
        if (pct != last_pct && cb) {
            last_pct = pct;
            cb("正在写入新系统...", pct);
        }
    }

    free(buf);
    fclose(f);

    if (err != ESP_OK) {
        esp_ota_abort(ota_handle);
        return err;
    }

    // Step 3: Verify image integrity & finalize OTA
    if (cb) cb("正在校验固件完整性...", 95);
    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        snprintf(err_msg, err_msg_len, "固件校验未通过");
        return err;
    }

    err = esp_ota_set_boot_partition(ota0);
    if (err != ESP_OK) {
        snprintf(err_msg, err_msg_len, "设置启动分区失败");
        return err;
    }

    // Step 4: Restore new OS NVS & record active OS + history
    if (cb) cb("正在恢复系统设置...", 98);
    restore_or_clean_nvs(os_filename, prev_os_filename);
    sd_write_active_os(os_filename);
    sd_history_record(os_filename, "LAUNCH");

    if (cb) cb("切换完成，正在重启...", 100);
    return ESP_OK;
}

esp_err_t flasher_backup_current_os(const char *dst_filename,
                                    flash_progress_cb_t cb,
                                    char *err_msg,
                                    size_t err_msg_len) {
    const esp_partition_t *ota0 = get_ota0();
    if (!ota0) {
        snprintf(err_msg, err_msg_len, "ota_0 分区缺失");
        return ESP_ERR_NOT_FOUND;
    }

    esp_partition_pos_t pos = {
        .offset = ota0->address,
        .size = ota0->size,
    };
    esp_image_metadata_t meta;
    memset(&meta, 0, sizeof(meta));
    esp_err_t err = esp_image_get_metadata(&pos, &meta);
    if (err != ESP_OK || meta.image_len == 0 || meta.image_len > ota0->size) {
        snprintf(err_msg, err_msg_len, "当前分区无有效系统");
        return ESP_ERR_INVALID_STATE;
    }

    char path[256];
    snprintf(path, sizeof(path), "%s/%s", OS_DIR_PATH, dst_filename);
    FILE *f = fopen(path, "wb");
    if (!f) {
        snprintf(err_msg, err_msg_len, "无法创建备份文件");
        return ESP_FAIL;
    }

    uint8_t *buf = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) buf = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        snprintf(err_msg, err_msg_len, "内存不足");
        return ESP_ERR_NO_MEM;
    }

    uint32_t total = meta.image_len;
    uint32_t done = 0;
    int last_pct = -1;

    while (done < total) {
        uint32_t chunk = (total - done > CHUNK_SIZE) ? CHUNK_SIZE : (total - done);
        err = esp_partition_read(ota0, done, buf, chunk);
        if (err != ESP_OK) {
            snprintf(err_msg, err_msg_len, "写入 Flash 失败");
            break;
        }
        if (fwrite(buf, 1, chunk, f) != chunk) {
            err = ESP_FAIL;
            snprintf(err_msg, err_msg_len, "写入内存卡失败");
            break;
        }
        done += chunk;
        int pct = (int)((done * 100ULL) / total);
        if (pct != last_pct && cb) {
            last_pct = pct;
            cb("正在读取并备份...", pct);
        }
    }

    free(buf);
    fclose(f);
    return err;
}

void flasher_boot_current_os(void) {
    const esp_partition_t *ota0 = get_ota0();
    if (ota0) {
        esp_ota_set_boot_partition(ota0);
    }
    sd_unmount();
    esp_restart();
}
