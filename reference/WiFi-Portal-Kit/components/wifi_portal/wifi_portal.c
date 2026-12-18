#include "wifi_portal.h"
#include "wpqr.h"
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "esp_wifi.h"
#include "esp_random.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "nvs.h"
#include "cJSON.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"

static atomic_bool in_use, dns_running, joined;
enum { IDLE, CONNECTING, SAVED, FAILED };
static atomic_int phase;
static QueueHandle_t requests;
static EventGroupHandle_t station;
static const int got_ip=1, disconnected=2;
extern const char html[] asm("_binary_wifi_portal_html_start");
#include "portal_dns.inc"

static void on_event(void *unused,esp_event_base_t base,int32_t id,void *event){
    if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP)xEventGroupSetBits(station,got_ip);
    if(base!=WIFI_EVENT)return;
    if(id==WIFI_EVENT_STA_DISCONNECTED)xEventGroupSetBits(station,disconnected);
    if(id==WIFI_EVENT_AP_STACONNECTED)joined=true;
    if(id==WIFI_EVENT_AP_STADISCONNECTED)joined=false;
}

static esp_err_t reply(httpd_req_t *r,const char *body){
    httpd_resp_set_type(r,"application/json");
    return httpd_resp_sendstr(r,body);
}
static esp_err_t networks(httpd_req_t *r){
    wifi_ap_record_t *aps=calloc(20,sizeof *aps);
    cJSON *root=cJSON_CreateObject();
    cJSON *list=root?cJSON_AddArrayToObject(root,"entries"):NULL;
    uint16_t count=20;
    if(aps && list && phase!=CONNECTING && esp_wifi_scan_start(NULL,true)==ESP_OK &&
       esp_wifi_scan_get_ap_records(&count,aps)==ESP_OK){
        for(int i=0;i<count;i++){
            char hex[65]={0};
            for(int k=0;k<32 && aps[i].ssid[k];k++)snprintf(hex+2*k,3,"%02x",aps[i].ssid[k]);
            if(!*hex)continue;
            cJSON *item=cJSON_CreateObject();
            if(!item)break;
            cJSON_AddItemToArray(list,item);
            cJSON_AddStringToObject(item,"ssid_hex",hex);
        }
    }
    free(aps);
    char *body=list?cJSON_PrintUnformatted(root):NULL;
    cJSON_Delete(root);
    if(!body)return httpd_resp_send_500(r);
    esp_err_t err=reply(r,body);free(body);return err;
}
static esp_err_t serve(httpd_req_t *r){
    if(!portal_request(r))return httpd_resp_send_err(r,403,"AP only");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    if(!strcmp(r->uri,"/")){
        httpd_resp_set_type(r,"text/html; charset=utf-8");
        return httpd_resp_sendstr(r,html);
    }
    if(!strcmp(r->uri,"/networks"))return networks(r);
    if(!strcmp(r->uri,"/status")){
        static const char *states[]={"{\"phase\":\"idle\"}","{\"phase\":\"connecting\"}","{\"phase\":\"saved\"}","{\"phase\":\"error\"}"};
        return reply(r,states[phase]);
    }
    char buf[640];size_t n=r->content_len;
    if(!n||n>=sizeof buf)return httpd_resp_send_err(r,400,"length");
    for(size_t used=0;used<n;){
        int got=httpd_req_recv(r,buf+used,n-used);
        if(got<=0)return ESP_FAIL;
        used+=got;
    }
    buf[n]=0;cJSON *j=cJSON_Parse(buf);
    char *s=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"ssid"));
    char *p=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"password"));
    wifi_config_t wifi={0};
    bool valid=s&&*s&&strlen(s)<=32&&p&&strlen(p)<=63;
    if(valid){memcpy(wifi.sta.ssid,s,strlen(s));memcpy(wifi.sta.password,p,strlen(p));}
    cJSON_Delete(j);
    if(!valid)return httpd_resp_send_err(r,400,"invalid");
    if(phase==SAVED||phase==CONNECTING)return httpd_resp_send_err(r,400,"busy");
    phase=CONNECTING;
    if(xQueueSend(requests,&wifi,0)!=pdTRUE){phase=FAILED;return httpd_resp_send_500(r);}
    return reply(r,"{}");
}

static esp_err_t start_web(httpd_handle_t *server){
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
    cfg.lru_purge_enable=true;cfg.stack_size=7168;
    esp_err_t e=httpd_start(server,&cfg);
    const char *paths[]={"/","/status","/networks","/connect"};
    for(unsigned i=0;e==ESP_OK && i<4;i++){
        httpd_uri_t route={.uri=paths[i],.method=i<2?HTTP_GET:HTTP_POST,.handler=serve};
        e=httpd_register_uri_handler(*server,&route);
    }
    if(e==ESP_OK)e=httpd_register_err_handler(*server,HTTPD_404_NOT_FOUND,portal_redirect);
    return e;
}
static bool connect_station(wifi_config_t *wifi){
    xEventGroupClearBits(station,got_ip|disconnected);
    if(esp_wifi_set_config(WIFI_IF_STA,wifi)!=ESP_OK || esp_wifi_connect()!=ESP_OK)return false;
    EventBits_t result=xEventGroupWaitBits(station,got_ip|disconnected,pdTRUE,pdFALSE,pdMS_TO_TICKS(22000));
    if(result&got_ip)return true;
    if(!(result&disconnected)){
        esp_wifi_disconnect();
        xEventGroupWaitBits(station,disconnected,pdTRUE,pdFALSE,pdMS_TO_TICKS(1000));
    }
    return false;
}
bool wifi_portal_pixel(const wifi_portal_view_t *v,int x,int y){
    return v && v->qr && wpqr_getModule(v->qr,x,y);
}
static void show(wifi_portal_display_t display,void *ctx,wifi_portal_stage_t stage,const wifi_config_t *ap){
    if(!display)return;
    uint8_t work[wpqr_BUFFER_LEN_FOR_VERSION(6)],qr[sizeof work];char link[128];
    const char *s=(const char *)ap->ap.ssid,*p=(const char *)ap->ap.password;
    snprintf(link,sizeof link,"WIFI:T:WPA;S:%s;P:%s;;",s,p);
    if(joined)strcpy(link,"http://192.168.4.1/");
    wifi_portal_view_t v={.stage=stage,.ssid=s,.password=p};
    if(stage!=WIFI_PORTAL_CONNECTED && wpqr_encodeText(link,work,qr,wpqr_Ecc_MEDIUM,1,6,wpqr_Mask_AUTO,true)){
        v.qr=qr;v.modules=wpqr_getSize(qr);
    }
    display(&v,ctx);
}

/* Store only the two station fields, independent of IDF wifi_config_t layout. */
typedef struct {uint8_t ssid[32],password[64];} saved_network_t;
esp_err_t wifi_portal_connect(bool force_setup,wifi_portal_display_t display,void *context){
    if(atomic_exchange(&in_use,true))return ESP_ERR_INVALID_STATE;
    esp_err_t err=ESP_OK;bool started=false;
    esp_event_handler_instance_t wh=NULL,ih=NULL;
    nvs_handle_t store=0;httpd_handle_t server=NULL;
    wifi_config_t ap={0},wifi={0};saved_network_t saved={0};
    size_t bytes=sizeof saved;
    esp_netif_t *ap_if=esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    uint8_t mac[6];
    joined=false;phase=IDLE;
    requests=xQueueCreate(1,sizeof wifi);station=xEventGroupCreate();
    if(!requests||!station){err=ESP_ERR_NO_MEM;goto cleanup;}
    if(!ap_if || !esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")){err=ESP_ERR_INVALID_STATE;goto cleanup;}
#define TRY(op) do {err=(op);if(err!=ESP_OK)goto cleanup;} while(0)
    TRY(nvs_open("wifi_portal",NVS_READWRITE,&store));
    TRY(esp_event_handler_instance_register(WIFI_EVENT,ESP_EVENT_ANY_ID,on_event,NULL,&wh));
    TRY(esp_event_handler_instance_register(IP_EVENT,IP_EVENT_STA_GOT_IP,on_event,NULL,&ih));
    TRY(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    if(!force_setup && nvs_get_blob(store,"station_v1",&saved,&bytes)==ESP_OK && bytes==sizeof saved && saved.ssid[0]){
        memcpy(wifi.sta.ssid,saved.ssid,sizeof saved.ssid);
        memcpy(wifi.sta.password,saved.password,sizeof saved.password);
        TRY(esp_wifi_set_mode(WIFI_MODE_STA));TRY(esp_wifi_start());started=true;
        if(connect_station(&wifi))goto success;
        TRY(esp_wifi_stop());started=false;
    }
    TRY(esp_wifi_set_mode(WIFI_MODE_APSTA));TRY(esp_wifi_get_mac(WIFI_IF_STA,mac));
    snprintf((char *)ap.ap.ssid,sizeof ap.ap.ssid,"FoloTalk-%x%02x%02x-%03u",mac[3]&15,mac[4],mac[5],(unsigned)(esp_random()%1000));
    snprintf((char *)ap.ap.password,sizeof ap.ap.password,"%08X%04X",(unsigned)esp_random(),(unsigned)(esp_random()&65535));
    ap.ap.channel=6;ap.ap.authmode=WIFI_AUTH_WPA2_PSK;ap.ap.max_connection=1;
    esp_netif_dns_info_t dns={0};dns.ip.type=ESP_IPADDR_TYPE_V4;dns.ip.u_addr.ip4.addr=inet_addr("192.168.4.1");
    esp_netif_dhcps_stop(ap_if);
    uint8_t offer=2;
    TRY(esp_netif_dhcps_option(ap_if,ESP_NETIF_OP_SET,ESP_NETIF_DOMAIN_NAME_SERVER,&offer,sizeof offer));
    TRY(esp_netif_set_dns_info(ap_if,ESP_NETIF_DNS_MAIN,&dns));
    TRY(esp_netif_dhcps_start(ap_if));
    TRY(esp_wifi_set_config(WIFI_IF_AP,&ap));TRY(esp_wifi_start());started=true;
    TRY(start_web(&server));
    portal_active=true;dns_running=true;
    if(xTaskCreate(portal_dns,"wifi_setup_dns",4096,NULL,4,NULL)!=pdPASS){
        dns_running=false;err=ESP_ERR_NO_MEM;goto cleanup;
    }
    int previous=-1;
    for(;;){
        int stage=phase==FAILED?WIFI_PORTAL_RETRY:joined?WIFI_PORTAL_OPEN_PAGE:WIFI_PORTAL_JOIN;
        int view=stage*2+(joined?1:0);
        if(previous!=view){show(display,context,stage,&ap);previous=view;}
        if(xQueueReceive(requests,&wifi,pdMS_TO_TICKS(160))!=pdTRUE)continue;
        show(display,context,WIFI_PORTAL_CONNECTING,&ap);
        if(!connect_station(&wifi)){phase=FAILED;previous=-1;continue;}
        memcpy(saved.ssid,wifi.sta.ssid,sizeof saved.ssid);
        memcpy(saved.password,wifi.sta.password,sizeof saved.password);
        TRY(nvs_set_blob(store,"station_v1",&saved,sizeof saved));TRY(nvs_commit(store));
        phase=SAVED;vTaskDelay(pdMS_TO_TICKS(1800));
        TRY(esp_wifi_set_mode(WIFI_MODE_STA));break;
    }
success:
    show(display,context,WIFI_PORTAL_CONNECTED,&ap);
cleanup:
    portal_active=false;
    if(server)httpd_stop(server);
    while(dns_running)vTaskDelay(pdMS_TO_TICKS(20));
    if(ih)esp_event_handler_instance_unregister(IP_EVENT,IP_EVENT_STA_GOT_IP,ih);
    if(wh)esp_event_handler_instance_unregister(WIFI_EVENT,ESP_EVENT_ANY_ID,wh);
    if(err!=ESP_OK && started)esp_wifi_stop();
    if(store)nvs_close(store);
    if(station)vEventGroupDelete(station);
    if(requests)vQueueDelete(requests);
    in_use=false;
    return err;
#undef TRY
}
