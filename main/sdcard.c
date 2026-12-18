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
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed: %s", esp_err_to_name(err));
        s_card = NULL;
        // ESP_FAIL means card responded over SDMMC, but filesystem is not FAT32 (e.g. exFAT)
        s_status = (err == ESP_FAIL) ? SD_STATUS_BAD_FS : SD_STATUS_NO_CARD;
        return err;
    }

    s_status = SD_STATUS_OK;

    // Ensure /sdcard/OS and /sdcard/OS/.nvs exist
    mkdir(OS_DIR_PATH, 0775);
    mkdir(NVS_DIR_PATH, 0775);

    ESP_LOGI(TAG, "SD mounted: %s", s_card->cid.name);
    return ESP_OK;
}

esp_err_t sd_format_fat32(void) {
    sd_unmount();

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = true,
        .max_files = 6,
        .allocation_unit_size = 64 * 1024,
    };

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

    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &s_card);
    if (err != ESP_OK) {
        s_card = NULL;
        s_status = SD_STATUS_NO_CARD;
        return err;
    }

    s_status = SD_STATUS_OK;
    mkdir(OS_DIR_PATH, 0775);
    mkdir(NVS_DIR_PATH, 0775);
    return ESP_OK;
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
    return true;
}
