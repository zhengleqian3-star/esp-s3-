#include "wifi_portal.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include <stdio.h>

/* Serial-only demo. Replace this callback with the screen renderer on your board. */
static void display(const wifi_portal_view_t *v,void *context){
    if(v->stage==WIFI_PORTAL_CONNECTED){puts("Wi-Fi connected");return;}
    printf("\n%s\n",v->stage==WIFI_PORTAL_JOIN?"Scan to join Wi-Fi":
           v->stage==WIFI_PORTAL_RETRY?"Connection failed, retry on phone":
           v->stage==WIFI_PORTAL_CONNECTING?"Connecting...":"Open http://192.168.4.1/");
    if(!v->qr)return;
    for(int y=-4;y<v->modules+4;y++){
        for(int x=-4;x<v->modules+4;x++)
            fputs(wifi_portal_pixel(v,x,y)?"\033[40m  ":"\033[47m  ",stdout);
        puts("\033[0m");
    }
}

void app_main(void){
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(wifi_portal_connect(false,display,NULL));
    /* Start the network features of the host firmware here. */
}
