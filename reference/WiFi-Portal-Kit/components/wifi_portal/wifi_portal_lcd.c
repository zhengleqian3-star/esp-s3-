#include "wifi_portal_lcd.h"
#define RGB565(v) ((((v)>>8)&0xf800)|(((v)>>5)&0x07e0)|(((v)>>3)&0x001f))
void wifi_portal_draw_240x320(const wifi_portal_view_t *v,void *context){
    wifi_portal_lcd_t *lcd=context;
    if(!lcd||!lcd->rect||!lcd->text)return;
    void *u=lcd->user;
    const uint16_t accent=RGB565(0x00e4ef),dim=RGB565(0xcfd9e7);
    static const char *titles[]={"扫码加入设备热点","扫码打开配网页","正在连接 Wi-Fi","连接失败 请重试","Wi-Fi 已连接"};
    lcd->rect(u,0,0,240,320,RGB565(0x030916));
    lcd->text(u,18,titles[v->stage],accent);
    if(v->qr){
        int k=178/(v->modules+8),width=k*(v->modules+8),left=(240-width)/2;
        lcd->rect(u,left,44,width,width,0xffff);
        for(int y=0;y<v->modules;y++)
            for(int x=0;x<v->modules;x++)
                if(wifi_portal_pixel(v,x,y))lcd->rect(u,left+(x+4)*k,44+(y+4)*k,k,k,0);
        lcd->text(u,224,v->ssid,0xffff);
        lcd->text(u,244,v->stage==WIFI_PORTAL_JOIN?v->password:"手机连接后打开配网页",accent);
        lcd->text(u,265,"192.168.4.1",0xffff);
        lcd->text(u,288,v->stage==WIFI_PORTAL_JOIN?"用手机扫码连接热点":"未弹出时请扫上方码",dim);
    }
    if(lcd->present)lcd->present(u);
}
