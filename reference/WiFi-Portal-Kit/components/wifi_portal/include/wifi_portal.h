#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { WIFI_PORTAL_JOIN, WIFI_PORTAL_OPEN_PAGE, WIFI_PORTAL_CONNECTING,
               WIFI_PORTAL_RETRY, WIFI_PORTAL_CONNECTED } wifi_portal_stage_t;
typedef struct {
    wifi_portal_stage_t stage;
    const char *ssid;
    const char *password;  /* Temporary setup hotspot password only. */
    const uint8_t *qr;
    int modules;
} wifi_portal_view_t;
typedef void (*wifi_portal_display_t)(const wifi_portal_view_t *view, void *context);
bool wifi_portal_pixel(const wifi_portal_view_t *view, int x, int y);
/* Call on a worker/app_main task after esp_wifi_init, before esp_wifi_start.
 * Returns ESP_OK with STA connected and credentials stored. This call blocks. */
esp_err_t wifi_portal_connect(bool force_setup, wifi_portal_display_t display, void *context);
#ifdef __cplusplus
}
#endif
