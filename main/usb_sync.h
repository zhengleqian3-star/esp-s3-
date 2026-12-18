#pragma once
#include <stdbool.h>
#include "flasher.h"

typedef void (*usb_reload_cb_t)(void);

void usb_sync_init(flash_progress_cb_t prog_cb, usb_reload_cb_t reload_cb);
bool usb_sync_is_busy(void);
