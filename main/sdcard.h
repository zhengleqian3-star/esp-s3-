#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#define MAX_OS_ITEMS      48
#define MAX_OS_NAME       96
#define MAX_HISTORY_ITEMS 16

typedef struct {
    char name[MAX_OS_NAME];
    uint32_t size_bytes;
} os_entry_t;

typedef struct {
    char name[MAX_OS_NAME];
    char action[16];   // "LAUNCH" or "USB"
} history_entry_t;

typedef enum {
    SD_STATUS_OK = 0,
    SD_STATUS_NO_CARD,
    SD_STATUS_BAD_FS,
} sd_status_t;

typedef void (*sd_format_progress_cb_t)(const char *stage, int percent);

esp_err_t sd_mount(void);
esp_err_t sd_format_fat32(sd_format_progress_cb_t cb);
void sd_unmount(void);
bool sd_is_mounted(void);
sd_status_t sd_get_status(void);
int sd_scan_os_list(os_entry_t *out_list, int max_items);
bool sd_read_active_os(char *out_name, size_t max_len);
void sd_write_active_os(const char *name);
bool sd_delete_os(const char *name);
void sd_renumber_os_list(void);
bool sd_get_space_info(uint64_t *used_bytes, uint64_t *free_bytes, uint64_t *total_bytes);
void sd_history_record(const char *name, const char *action);
int sd_history_load(history_entry_t *out_list, int max_items);
int sd_fav_load(char out_names[][MAX_OS_NAME], int max_items);
bool sd_fav_contains(const char *name);
bool sd_fav_toggle(const char *name);
