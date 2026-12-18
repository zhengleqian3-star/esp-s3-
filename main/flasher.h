#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef void (*flash_progress_cb_t)(const char *stage, int percent);

esp_err_t flasher_switch_os(const char *os_filename,
                            const char *prev_os_filename,
                            flash_progress_cb_t cb,
                            char *err_msg,
                            size_t err_msg_len);

esp_err_t flasher_backup_current_os(const char *dst_filename,
                                    flash_progress_cb_t cb,
                                    char *err_msg,
                                    size_t err_msg_len);

void flasher_boot_current_os(void);
