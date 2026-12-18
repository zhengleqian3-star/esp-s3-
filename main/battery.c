#include "battery.h"
#include "board_pins.h"

#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

static const char *TAG = "battery";

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_inited = false;

static int cmp_int(const void *a, const void *b) {
    return (*(const int *)a) - (*(const int *)b);
}

// Piecewise LiPo discharge curve (mV -> %)
static int mv_to_percent(int mv) {
    static const struct { int mv; int pct; } lut[] = {
        { 3300,   0 },
        { 3450,   5 },
        { 3600,  15 },
        { 3700,  28 },
        { 3760,  40 },
        { 3820,  55 },
        { 3900,  70 },
        { 4000,  84 },
        { 4100,  94 },
        { 4180, 100 },
    };
    const int n = (int)(sizeof(lut) / sizeof(lut[0]));
    if (mv <= lut[0].mv) return 0;
    if (mv >= lut[n - 1].mv) return 100;
    for (int i = 1; i < n; i++) {
        if (mv <= lut[i].mv) {
            int dm = lut[i].mv - lut[i - 1].mv;
            int dp = lut[i].pct - lut[i - 1].pct;
            return lut[i - 1].pct + ((mv - lut[i - 1].mv) * dp) / dm;
        }
    }
    return 100;
}

void battery_init(void) {
    if (s_inited) return;

    // Charging status pin (GPIO 42, active LOW)
    gpio_config_t chg_cfg = {
        .pin_bit_mask = (1ULL << PIN_CHG_STAT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&chg_cfg);

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    if (adc_oneshot_new_unit(&unit_cfg, &s_adc) != ESP_OK) {
        ESP_LOGW(TAG, "adc_oneshot_new_unit failed");
        s_adc = NULL;
        return;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_oneshot_config_channel(s_adc, ADC_CHANNEL_6, &chan_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "adc_oneshot_config_channel failed");
        adc_oneshot_del_unit(s_adc);
        s_adc = NULL;
        return;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = ADC_CHANNEL_6,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali) != ESP_OK) {
        s_cali = NULL;
    }
#endif

    s_inited = true;
}

void battery_read(battery_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_inited || !s_adc) return;

    int samples[16];
    int got = 0;
    for (int i = 0; i < 16; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, ADC_CHANNEL_6, &raw) == ESP_OK) {
            int mv = 0;
            if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
                samples[got++] = mv;
            } else {
                // Fallback linear approximation for 12dB atten (~3100mV full scale)
                samples[got++] = (raw * 3100) / 4095;
            }
        }
    }

    if (got < 6) return;
    qsort(samples, (size_t)got, sizeof(int), cmp_int);

    // Trim lowest 2 and highest 2 samples
    int sum = 0;
    int cnt = 0;
    for (int i = 2; i < got - 2; i++) {
        sum += samples[i];
        cnt++;
    }
    if (cnt <= 0) return;

    // Badge-5 LCD v2 uses 1:1 voltage divider -> Vbat = Vadc * 2
    int vbat_mv = (sum * 2 + cnt / 2) / cnt;
    out->voltage_mv = vbat_mv;
    out->charging = (gpio_get_level(PIN_CHG_STAT) == 0);
    if (vbat_mv >= 2500 && vbat_mv <= 4600) {
        out->valid = true;
        out->percent = mv_to_percent(vbat_mv);
    }
}
