#include "display.h"
#include "board_pins.h"
#include "font8x8.h"
#include "font_cn16.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "disp";
static esp_lcd_panel_handle_t s_panel = NULL;
static uint16_t *s_fb = NULL;
static uint16_t *s_shadow = NULL;
static bool s_shadow_valid = false;
static uint16_t *s_dma_buf = NULL;
static SemaphoreHandle_t s_dma_done = NULL;

#define DMA_STRIP_LINES 20
#define DMA_STRIP_BYTES (LCD_H_RES * DMA_STRIP_LINES * sizeof(uint16_t))

static bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                          esp_lcd_panel_io_event_data_t *edata,
                                          void *user_ctx) {
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    if (s_dma_done) {
        xSemaphoreGiveFromISR(s_dma_done, &woken);
    }
    return woken == pdTRUE;
}

typedef struct {
    uint8_t reg;
    uint8_t len;
    uint8_t data[14];
} st7789_init_cmd_t;

// Exact ST7789 Badge-5 LCD v2 vendor registers from pocket_terminal.bin
static const st7789_init_cmd_t BADGE5_PANEL_CMDS[] = {
    { 0xB2,  5, { 0x0C, 0x0C, 0x00, 0x33, 0x33 } },
    { 0xB7,  1, { 0x35 } },
    { 0xBB,  1, { 0x19 } },
    { 0xC0,  1, { 0x2C } },
    { 0xC2,  1, { 0x01 } },
    { 0xC3,  1, { 0x12 } },
    { 0xC4,  1, { 0x20 } },
    { 0xC6,  1, { 0x1E } },
    { 0xD0,  2, { 0xA4, 0xA1 } },
    { 0xE0, 14, { 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23 } },
    { 0xE1, 14, { 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23 } },
};

esp_err_t disp_init(void) {
    // Match badge_board::powerOn() output initialization
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << PIN_AUX_OUT_3) | (1ULL << PIN_AUX_OUT_4) | (1ULL << PIN_LCD_BL),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&out_cfg);
    gpio_set_level(PIN_AUX_OUT_3, 0);
    gpio_set_level(PIN_AUX_OUT_4, 0);
    gpio_set_level(PIN_LCD_BL, 0);

    // Full framebuffer in PSRAM + internal DMA-capable strip bounce buffer (9600 B)
    s_fb = heap_caps_malloc(LCD_H_RES * LCD_V_RES * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_fb) {
        s_fb = heap_caps_malloc(LCD_H_RES * LCD_V_RES * sizeof(uint16_t), MALLOC_CAP_8BIT);
    }
    s_shadow = heap_caps_malloc(LCD_H_RES * LCD_V_RES * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_shadow_valid = false;
    s_dma_buf = heap_caps_malloc(DMA_STRIP_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_dma_done = xSemaphoreCreateBinary();
    if (!s_fb || !s_dma_buf || !s_dma_done) {
        ESP_LOGE(TAG, "Display buffer/sem alloc failed");
        return ESP_ERR_NO_MEM;
    }

    spi_bus_config_t buscfg = {
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DMA_STRIP_BYTES,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_LCD_DC,
        .cs_gpio_num = PIN_LCD_CS,
        .pclk_hz = 40 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 1,
        .on_color_trans_done = on_color_trans_done,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io_handle));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    vTaskDelay(pdMS_TO_TICKS(110));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));

    // Apply exact Badge-5 LCD v2 vendor init registers
    for (size_t i = 0; i < sizeof(BADGE5_PANEL_CMDS) / sizeof(BADGE5_PANEL_CMDS[0]); i++) {
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle,
                                                  BADGE5_PANEL_CMDS[i].reg,
                                                  BADGE5_PANEL_CMDS[i].data,
                                                  BADGE5_PANEL_CMDS[i].len));
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, 0, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel, false, false));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    // LEDC backlight on GPIO 14 (20kHz, 10-bit)
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t ch = {
        .gpio_num = PIN_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));

    disp_clear_grid();
    disp_flush();
    disp_set_backlight(85);
    ESP_LOGI(TAG, "Display initialized (240x320 ST7789 + DMA bounce)");
    return ESP_OK;
}

void disp_set_backlight(uint8_t percent) {
    if (percent > 100) percent = 100;
    uint32_t duty = (1023U * percent) / 100U;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void disp_clear(uint16_t color) {
    if (!s_fb) return;
    for (int i = 0; i < LCD_H_RES * LCD_V_RES; i++) {
        s_fb[i] = color;
    }
}

void disp_fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (!s_fb || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > LCD_H_RES ? LCD_H_RES : x + w;
    int y1 = y + h > LCD_V_RES ? LCD_V_RES : y + h;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = &s_fb[py * LCD_H_RES];
        for (int px = x0; px < x1; px++) {
            row[px] = color;
        }
    }
}

void disp_draw_rect(int x, int y, int w, int h, uint16_t color) {
    disp_fill_rect(x, y, w, 1, color);
    disp_fill_rect(x, y + h - 1, w, 1, color);
    disp_fill_rect(x, y, 1, h, color);
    disp_fill_rect(x + w - 1, y, 1, h, color);
}

static void draw_char(int x, int y, char c, uint16_t fg, int sx, int sy) {
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t *glyph = FONT8X8[(uint8_t)c - 0x20];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        if (!bits) continue;
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                disp_fill_rect(x + col * sx, y + row * sy, sx, sy, fg);
            }
        }
    }
}

void disp_draw_text(int x, int y, const char *text, uint16_t fg, int sx, int sy) {
    if (!text) return;
    int cx = x;
    while (*text) {
        if (*text == '\n') {
            cx = x;
            y += 8 * sy + 4;
        } else {
            draw_char(cx, y, *text, fg, sx, sy);
            cx += 8 * sx;
        }
        text++;
    }
}

static const uint8_t *find_cn16(uint16_t code) {
    size_t lo = 0, hi = FONT_CN16_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (FONT_CN16[mid].code == code) return FONT_CN16[mid].bitmap;
        if (FONT_CN16[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static void draw_cn16_glyph(int x, int y, const uint8_t *bmp, uint16_t fg) {
    if (!s_fb || !bmp) return;
    for (int row = 0; row < 16; row++) {
        int py = y + row;
        if (py < 0 || py >= LCD_V_RES) continue;
        uint16_t bits = ((uint16_t)bmp[row * 2] << 8) | bmp[row * 2 + 1];
        if (!bits) continue;
        uint16_t *dst = &s_fb[py * LCD_H_RES];
        for (int col = 0; col < 16; col++) {
            if (bits & (0x8000 >> col)) {
                int px = x + col;
                if (px >= 0 && px < LCD_H_RES) dst[px] = fg;
            }
        }
    }
}

void disp_draw_utf8(int x, int y, const char *utf8, uint16_t fg, int max_px) {
    if (!utf8) return;
    int cx = x;
    int limit_x = (max_px > 0) ? (x + max_px) : LCD_H_RES;
    const uint8_t *p = (const uint8_t *)utf8;
    while (*p) {
        if (*p == '\n') {
            cx = x;
            y += 20;
            p++;
            continue;
        }
        if (*p < 0x80) {
            if (cx + 8 > limit_x) break;
            draw_char(cx, y + 1, (char)*p, fg, 1, 2);
            cx += 8;
            p++;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            uint16_t cp = ((uint16_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
            const uint8_t *g = find_cn16(cp);
            if (g) {
                if (cx + 16 > limit_x) break;
                draw_cn16_glyph(cx, y, g, fg);
                cx += 16;
            }
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            uint16_t cp = ((uint16_t)(p[0] & 0x0F) << 12) |
                          ((uint16_t)(p[1] & 0x3F) << 6) |
                          (p[2] & 0x3F);
            p += 3;
            const uint8_t *g = find_cn16(cp);
            if (g) {
                if (cx + 16 > limit_x) break;
                draw_cn16_glyph(cx, y, g, fg);
                cx += 16;
            } else {
                if (cx + 8 > limit_x) break;
                draw_char(cx, y + 1, '?', fg, 1, 2);
                cx += 8;
            }
        } else {
            p++;
        }
    }
}

void disp_draw_progress(int x, int y, int w, int h, int percent, uint16_t bar_col) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    disp_fill_rect(x, y, w, h, COL_CARD_BG);
    disp_draw_rect2(x, y, w, h, COL_INK);
    int inner_w = ((w - 6) * percent) / 100;
    if (inner_w > 0) {
        disp_fill_rect(x + 3, y + 3, inner_w, h - 6, bar_col);
    }
}

void disp_clear_grid(void) {
    disp_clear(COL_CREAM);
    if (!s_fb) return;
    for (int y = 4; y < LCD_V_RES; y += 12) {
        uint16_t *row = &s_fb[y * LCD_H_RES];
        for (int x = 4; x < LCD_H_RES; x += 12) {
            row[x] = COL_GRID;
        }
    }
}

void disp_draw_rect2(int x, int y, int w, int h, uint16_t color) {
    disp_fill_rect(x, y, w, 2, color);
    disp_fill_rect(x, y + h - 2, w, 2, color);
    disp_fill_rect(x, y, 2, h, color);
    disp_fill_rect(x + w - 2, y, 2, h, color);
}

void disp_draw_card(int x, int y, int w, int h, uint16_t fill, bool shadow) {
    if (shadow) {
        disp_fill_rect(x + 2, y + 2, w, h, COL_SHADOW);
    }
    disp_fill_rect(x, y, w, h, fill);
    disp_draw_rect2(x, y, w, h, COL_INK);
}

void disp_draw_lightning(int x, int y, uint16_t color) {
    // Crisp 7x11 pixel lightning bolt bitmap
    static const uint8_t BOLT[11] = {
        0x18, // ...##..
        0x30, // ..##...
        0x60, // .##....
        0xFC, // ######.
        0xFE, // #######
        0x1C, // ...###.
        0x38, // ..###..
        0x70, // .###...
        0x60, // .##....
        0xC0, // ##.....
        0x80, // #......
    };
    if (!s_fb) return;
    for (int r = 0; r < 11; r++) {
        int py = y + r;
        if (py < 0 || py >= LCD_V_RES) continue;
        uint8_t bits = BOLT[r];
        for (int c = 0; c < 7; c++) {
            if (bits & (0x80 >> c)) {
                int px = x + c;
                if (px >= 0 && px < LCD_H_RES) {
                    s_fb[py * LCD_H_RES + px] = color;
                }
            }
        }
    }
}

void disp_draw_dot(int cx, int cy, int r, uint16_t fill, uint16_t border) {
    if (!s_fb) return;
    int r2 = r * r;
    int rb2 = (r - 1) * (r - 1);
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= LCD_V_RES) continue;
        for (int dx = -r; dx <= r; dx++) {
            int px = cx + dx;
            if (px < 0 || px >= LCD_H_RES) continue;
            int d2 = dx * dx + dy * dy;
            if (d2 <= rb2) {
                s_fb[py * LCD_H_RES + px] = fill;
            } else if (d2 <= r2) {
                s_fb[py * LCD_H_RES + px] = border;
            }
        }
    }
}

void disp_flush(void) {
    if (!s_panel || !s_fb || !s_dma_buf) return;
    int first_y = 0, end_y = LCD_V_RES;
    if (s_shadow && s_shadow_valid) {
        first_y = LCD_V_RES;
        end_y = 0;
        const size_t row_bytes = (size_t)LCD_H_RES * sizeof(uint16_t);
        for (int y = 0; y < LCD_V_RES; y++) {
            const size_t off = (size_t)y * LCD_H_RES;
            if (memcmp(&s_fb[off], &s_shadow[off], row_bytes) != 0) {
                if (first_y == LCD_V_RES) first_y = y;
                end_y = y + 1;
            }
        }
        if (first_y >= end_y) return; // Static frame: 0 SPI bytes sent!
    }
    for (int y = first_y; y < end_y; y += DMA_STRIP_LINES) {
        int h = (y + DMA_STRIP_LINES <= end_y) ? DMA_STRIP_LINES : (end_y - y);
        const size_t off = (size_t)y * LCD_H_RES;
        const size_t bytes = (size_t)LCD_H_RES * (size_t)h * sizeof(uint16_t);
        memcpy(s_dma_buf, &s_fb[off], bytes);
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, LCD_H_RES, y + h, s_dma_buf);
        xSemaphoreTake(s_dma_done, pdMS_TO_TICKS(200));
        if (s_shadow) memcpy(&s_shadow[off], &s_fb[off], bytes);
    }
    if (s_shadow) s_shadow_valid = true;
}
