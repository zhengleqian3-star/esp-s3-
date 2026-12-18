#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

// RGB565 helper (byte-swapped for SPI ST7789 big-endian pixel stream)
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((c >> 8) | (c << 8));
}

// Retro-Tech / Y2K Cartridge Aesthetic Palette (Image 1)
#define COL_CREAM       rgb565(242, 239, 226) // #F2EFE2 Warm Cream Paper Background
#define COL_GRID        rgb565(224, 219, 200) // Subtle drafting dot-grid
#define COL_CARD_BG     rgb565(252, 250, 244) // Crisp Ivory Card surface
#define COL_SHADOW      rgb565(208, 203, 184) // Soft hard-offset card shadow
#define COL_INK         rgb565(30,  32,  34)  // #1E2022 Deep Charcoal Ink / 2px Borders
#define COL_DARK_BAR    rgb565(43,  47,  51)  // #2B2F33 Dark Slate Footer/Badge
#define COL_MUTED_INK   rgb565(108, 114, 118) // Muted Secondary Text
#define COL_LIME        rgb565(166, 216, 84)  // #A6D854 Acid-Lime Selected / Progress
#define COL_LIME_DARK   rgb565(112, 162, 42)  // Deeper Lime accent
#define COL_YELLOW_PILL rgb565(246, 213, 74)  // #F6D54A Golden Yellow Battery/Status Pill
#define COL_ACTIVE_DOT  rgb565(46,  204, 113) // Bright Green Active OS indicator
#define COL_RED_ALERT   rgb565(226, 68,  72)  // Retro Crimson Warning / Delete
#define COL_WHITE_TXT   rgb565(248, 246, 240) // Warm White on Dark Slate

esp_err_t disp_init(void);
void disp_set_backlight(uint8_t percent);
void disp_clear(uint16_t color);
void disp_clear_grid(void);
void disp_fill_rect(int x, int y, int w, int h, uint16_t color);
void disp_draw_rect(int x, int y, int w, int h, uint16_t color);
void disp_draw_rect2(int x, int y, int w, int h, uint16_t color);
void disp_draw_card(int x, int y, int w, int h, uint16_t fill, bool shadow);
void disp_draw_dot(int cx, int cy, int r, uint16_t fill, uint16_t border);
void disp_draw_lightning(int x, int y, uint16_t color);
void disp_draw_text(int x, int y, const char *text, uint16_t fg, int sx, int sy);
void disp_draw_utf8(int x, int y, const char *utf8, uint16_t fg, int max_px);
void disp_draw_progress(int x, int y, int w, int h, int percent, uint16_t bar_col);
void disp_flush(void);
