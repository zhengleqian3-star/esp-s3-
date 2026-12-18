idf_component_register(SRCS "wifi_portal.c" "wpqr.c" "wifi_portal_lcd.c"
    INCLUDE_DIRS "include" EMBED_TXTFILES "wifi_portal.html"
    PRIV_REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_http_server esp_timer json lwip)

