#pragma once
#include "wifi_portal.h"
#ifdef __cplusplus
extern "C" {
#endif
/* RGB565 colors. text() centers a single UTF-8 line across the 240-pixel screen. */
typedef struct {
    void *user;
    void (*rect)(void *user,int x,int y,int w,int h,uint16_t rgb565);
    void (*text)(void *user,int y,const char *utf8,uint16_t rgb565);
    void (*present)(void *user);
} wifi_portal_lcd_t;
void wifi_portal_draw_240x320(const wifi_portal_view_t *view,void *lcd);
#ifdef __cplusplus
}
#endif
