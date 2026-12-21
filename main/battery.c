#include "battery.h"
#include "board_pins.h"

#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "soc/usb_serial_jtag_struct.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_rom_sys.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_log.h"

static const char *TAG = "battery";

// Real-world multimeter calibration ratio (measured 3.782V real vs 3.720V raw ADC -> 1.016)
#define VBAT_CAL_NUM   1016
#define VBAT_CAL_DEN   1000
// Launcher runs without Wi-Fi/BLE/audio load (~40mV higher than active OS load)
#define LAUNCHER_LIGHT_LOAD_COMP_MV  40

typedef struct {
    uint32_t magic;
    int16_t pct;
    int16_t mv;
    uint32_t check;
} rtc_bat_state_t;

#define RTC_BAT_MAGIC 0x4D424154UL
static RTC_NOINIT_ATTR rtc_bat_state_t s_rtc_bat;

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_inited = false;

// Smartphone-grade temporal filter + monotonic discharge anti-rebound state
static bool s_has_filter = false;
static int s_filtered_mv = 0;
static int s_min_mv = 0;
static int s_reported_pct = -1;
static bool s_prev_usb_conn = false;

static int cmp_int(const void *a, const void *b) {
    return (*(const int *)a) - (*(const int *)b);
}

// Real-world calibrated LiPo discharge curve (4.178V full -> 3.27V hardware cutoff)
static int mv_to_percent_loaded(int mv) {
    static const struct { int mv; int pct; } lut[] = {
        { 3280,   0 },
        { 3400,   3 },
        { 3520,  10 },
        { 3640,  20 },
        { 3730,  35 },
        { 3780,  48 },
        { 3830,  60 },
        { 3900,  72 },
        { 3990,  85 },
        { 4080,  95 },
        { 4160, 100 },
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

    // TP4056 STDBY pin (GPIO 42, active LOW = charge full/standby, 100k external pull-up)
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

    // Snapshot USB SOF frame counter before the 6.4ms ADC sampling window.
    // On ESP32-S3, USB host sends 1 SOF/ms when plugged in; counter freezes immediately when unplugged!
    uint32_t sof_before = USB_SERIAL_JTAG.fram_num.sof_frame_index;

    // 32 samples spread over ~6.4ms to average out TPS61023 boost & 20kHz backlight PWM ripple
    int samples[32];
    int got = 0;
    for (int i = 0; i < 32; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, ADC_CHANNEL_6, &raw) == ESP_OK) {
            int mv = 0;
            if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
                samples[got++] = mv;
            } else {
                samples[got++] = (raw * 3100) / 4095;
            }
        }
        esp_rom_delay_us(200);
    }

    uint32_t sof_after = USB_SERIAL_JTAG.fram_num.sof_frame_index;
    bool usb_conn = (sof_after != sof_before);

    if (got < 12) return;
    qsort(samples, (size_t)got, sizeof(int), cmp_int);

    // Trim lowest 25% and highest 25% to reject switching spikes
    int trim = got / 4;
    int sum = 0;
    int cnt = 0;
    for (int i = trim; i < got - trim; i++) {
        sum += samples[i];
        cnt++;
    }
    if (cnt <= 0) return;

    // Badge-5 LCD v2 uses R24=100k / R25=100k (1:1 divider) -> Vbat = Vadc * 2
    int vbat_mv = (sum * 2 + cnt / 2) / cnt;
    vbat_mv = (int)(((int64_t)vbat_mv * VBAT_CAL_NUM + VBAT_CAL_DEN / 2) / VBAT_CAL_DEN);

    // Low-pass EMA filter across reads to eliminate jitter
    if (!s_has_filter || abs(vbat_mv - s_filtered_mv) > 350) {
        s_filtered_mv = vbat_mv;
        s_min_mv = vbat_mv;
        s_has_filter = true;
    } else {
        s_filtered_mv = (s_filtered_mv * 7 + vbat_mv + 4) / 8;
        if (s_filtered_mv < s_min_mv) {
            s_min_mv = s_filtered_mv;
        }
    }

    bool stdby_full = (gpio_get_level(PIN_CHG_STAT) == 0);

    // When USB is unplugged, immediately reset voltage floor so charging indicator stops right away
    if (s_prev_usb_conn && !usb_conn) {
        s_min_mv = s_filtered_mv;
    }
    s_prev_usb_conn = usb_conn;

    // Detect charging WITHOUT false-triggering on a freshly full unplugged battery (>=4.14V)!
    // PC USB -> usb_conn; Wall charger -> stdby_full (GPIO 42 LOW) or voltage climbed >= 60mV
    bool likely_charging = stdby_full || usb_conn || (s_filtered_mv >= s_min_mv + 60);

    out->voltage_mv = s_filtered_mv;
    out->charging = likely_charging;
    out->is_full = stdby_full;

    if (s_filtered_mv >= 2500 && s_filtered_mv <= 4600) {
        out->valid = true;
        int eff_mv = s_filtered_mv - (likely_charging ? 0 : LAUNCHER_LIGHT_LOAD_COMP_MV);
        int raw_pct = stdby_full ? 100 : mv_to_percent_loaded(eff_mv);
        if (s_reported_pct < 0) {
            // Inherit soft-reboot discharge floor when not charging
            if (!likely_charging && esp_reset_reason() == ESP_RST_SW &&
                s_rtc_bat.magic == RTC_BAT_MAGIC &&
                s_rtc_bat.check == (RTC_BAT_MAGIC ^ (uint32_t)(uint16_t)s_rtc_bat.pct ^ ((uint32_t)(uint16_t)s_rtc_bat.mv << 16)) &&
                s_rtc_bat.pct >= 0 && s_rtc_bat.pct <= 100 &&
                s_rtc_bat.pct < raw_pct && (raw_pct - s_rtc_bat.pct) <= 15) {
                s_reported_pct = s_rtc_bat.pct;
            } else {
                s_reported_pct = raw_pct;
            }
        } else if (stdby_full) {
            s_reported_pct = 100;
        } else {
            int diff = raw_pct - s_reported_pct;
            if (diff <= -2) {
                // Smooth downward discharge (max -1% per refresh unless huge drop)
                s_reported_pct += (diff < -15) ? diff : -1;
            } else if (diff >= 2 && likely_charging) {
                // Only allow percentage to climb when genuinely charging (prevents load-relief rebound!)
                s_reported_pct += (diff > 15) ? diff : 1;
                s_min_mv = s_filtered_mv - 30;
            }
        }
        if (s_reported_pct < 0) s_reported_pct = 0;
        if (s_reported_pct > 100) s_reported_pct = 100;
        s_rtc_bat.magic = RTC_BAT_MAGIC;
        s_rtc_bat.pct = (int16_t)s_reported_pct;
        s_rtc_bat.mv = (int16_t)s_filtered_mv;
        s_rtc_bat.check = RTC_BAT_MAGIC ^ (uint32_t)(uint16_t)s_rtc_bat.pct ^ ((uint32_t)(uint16_t)s_rtc_bat.mv << 16);
        out->percent = s_reported_pct;
    }
}
