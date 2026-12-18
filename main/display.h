#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

// RGB565 helper (byte-swapped for SPI ST7789 big-endian pixel stream)
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((c >> 8) | (c << 8));
}

#define COL_BG          rgb565(14, 18, 28)
#define COL_HEADER      rgb565(26, 36, 58)
#define COL_CARD        rgb565(24, 31, 46)
#define COL_SEL         rgb565(36, 98, 210)
#define COL_ACCENT      rgb565(64, 180, 255)
#define COL_GREEN       rgb565(48, 208, 120)
#define COL_YELLOW      rgb565(250, 195, 50)
#define COL_RED         rgb565(235, 75, 85)
#define COL_WHITE       rgb565(242, 246, 252)
#define COL_MUTED       rgb565(135, 150, 175)
#define COL_BORDER      rgb565(48, 62, 90)

esp_err_t disp_init(void);
void disp_set_backlight(uint8_t percent);
void disp_clear(uint16_t color);
void disp_fill_rect(int x, int y, int w, int h, uint16_t color);
void disp_draw_rect(int x, int y, int w, int h, uint16_t color);
void disp_draw_text(int x, int y, const char *text, uint16_t fg, int sx, int sy);
void disp_draw_utf8(int x, int y, const char *utf8, uint16_t fg, int max_px);
void disp_draw_progress(int x, int y, int w, int h, int percent, uint16_t bar_col);
void disp_flush(void);
