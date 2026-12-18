#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "flasher.h"

typedef void (*usb_reload_cb_t)(void);

void usb_sync_init(flash_progress_cb_t prog_cb, usb_reload_cb_t reload_cb);
bool usb_sync_is_busy(void);
bool usb_sync_take_boot_request(char *out_name, size_t max_len);
