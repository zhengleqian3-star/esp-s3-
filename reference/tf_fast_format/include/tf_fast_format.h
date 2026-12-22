#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "sdmmc_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*tf_format_progress_cb_t)(const char *stage, int percent, void *ctx);

typedef enum {
    TF_MOUNT_OK = 0,
    TF_MOUNT_NO_CARD,
    TF_MOUNT_BAD_FS, // Card responded over SDMMC, but filesystem is not FAT32 (e.g. exFAT / unformatted / GPT)
} tf_mount_result_t;

// Try mounting Badge-5 1-bit SDMMC TF card (CLK=45, CMD=47, D0=21, internal pull-up) WITHOUT auto-formatting.
// Distinguishes TF_MOUNT_NO_CARD vs TF_MOUNT_BAD_FS so UI can prompt confirmation before formatting.
tf_mount_result_t tf_sd_mount_checked(const char *mount_point, int max_files, sdmmc_card_t **out_card);

// Fast 32KB internal-DMA multi-sector FAT32 formatter (32GB ~2s, 64GB ~4.5s, 128GB ~9s, 256GB ~18s).
// Wipes stale GPT, writes 4MiB-aligned MBR + FAT32 VBR/Backup/FSINFO/FAT1/FAT2/Root, mounts, and creates /OS, /OS/.nvs, /GAMES, /APPS.
esp_err_t tf_fast_format_fat32(const char *mount_point, int max_files,
                               tf_format_progress_cb_t cb, void *ctx,
                               sdmmc_card_t **out_card);

// If <mount_point>/OS has no .bin files, backs up currently running ota_0 firmware into
// <mount_point>/OS/01_<project>.bin via 32KB internal DMA buffer.
esp_err_t tf_backup_running_os_if_empty(const char *mount_point,
                                        tf_format_progress_cb_t cb, void *ctx,
                                        char *out_filename, size_t out_len);

// Mutex-protected shared /sdcard lifecycle for firmwares where multiple subsystems
// (e.g. avatar/profile storage + TF魔盒应用 + power standby) share one mount point.
tf_mount_result_t tf_shared_mount(const char *mount_point, int max_files, bool probe_existing);
void tf_shared_unmount(const char *mount_point);
sdmmc_card_t *tf_shared_card(void);
esp_err_t tf_shared_format(const char *mount_point, int max_files,
                           tf_format_progress_cb_t cb, void *ctx);

// Format an OS firmware filename under /sdcard/OS/ (e.g. "01_PassportOS.bin") into the exact
// same human-readable Chinese display name shown by MagicBox Launcher (e.g. "01 AI护照多宝箱").
// Always keep the original filename when writing /sdcard/OS/AUTOBOOT.TXT.
void tf_format_os_display_name(const char *filename, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif
