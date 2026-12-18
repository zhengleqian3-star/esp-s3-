#include "input.h"
#include "board_pins.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_timer.h"

static QueueHandle_t s_queue = NULL;

// Quadrature lookup table: index = (prev_ab << 2) | cur_ab
static const int8_t QDEC_TABLE[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0
};

static inline uint8_t read_enc_ab(void) {
    return (uint8_t)((gpio_get_level(PIN_ENC_A) << 1) | gpio_get_level(PIN_ENC_B));
}

typedef struct {
    int pin;
    input_event_t ev;
    int last_raw;
    int stable;
    int64_t change_us;
} btn_state_t;

static void input_task(void *arg) {
    (void)arg;
    uint8_t prev_ab = read_enc_ab();
    int enc_accum = 0;

    btn_state_t btns[3] = {
        { PIN_BTN_OK, INPUT_OK,   1, 1, 0 },
        { PIN_BTN_A,  INPUT_BACK, 1, 1, 0 },
        { PIN_BTN_B,  INPUT_ALT,  1, 1, 0 },
    };

    // Initialize to current physical state so holding Button A at boot doesn't fire a spurious BACK
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < 3; i++) {
        int lvl = gpio_get_level(btns[i].pin);
        btns[i].last_raw = lvl;
        btns[i].stable = lvl;
        btns[i].change_us = now;
    }

    int64_t ok_press_us = 0;
    bool ok_long_fired = false;

    while (1) {
        now = esp_timer_get_time();

        // Rotary encoder scan (4 transitions per detent)
        uint8_t cur_ab = read_enc_ab();
        if (cur_ab != prev_ab) {
            int8_t d = QDEC_TABLE[(prev_ab << 2) | cur_ab];
            prev_ab = cur_ab;
            enc_accum += d;
            if (enc_accum >= 4) {
                enc_accum = 0;
                input_event_t ev = INPUT_DOWN;
                xQueueSend(s_queue, &ev, 0);
            } else if (enc_accum <= -4) {
                enc_accum = 0;
                input_event_t ev = INPUT_UP;
                xQueueSend(s_queue, &ev, 0);
            }
        }

        // Button debounce (25 ms) + OK long-press detection (750 ms)
        for (int i = 0; i < 3; i++) {
            int raw = gpio_get_level(btns[i].pin);
            if (raw != btns[i].last_raw) {
                btns[i].last_raw = raw;
                btns[i].change_us = now;
            } else if (raw != btns[i].stable && (now - btns[i].change_us) >= 25000) {
                btns[i].stable = raw;
                if (i == 0) {
                    // OK button: short press fires on release, long press fires at 750ms while held
                    if (raw == 0) {
                        ok_press_us = now;
                        ok_long_fired = false;
                    } else {
                        if (!ok_long_fired && ok_press_us > 0) {
                            input_event_t ev = INPUT_OK;
                            xQueueSend(s_queue, &ev, 0);
                        }
                        ok_press_us = 0;
                        ok_long_fired = false;
                    }
                } else {
                    if (raw == 0) { // Active LOW press
                        xQueueSend(s_queue, &btns[i].ev, 0);
                    }
                }
            }
        }

        // Check OK long-press while held
        if (btns[0].stable == 0 && ok_press_us > 0 && !ok_long_fired) {
            if ((now - ok_press_us) >= 750000) {
                ok_long_fired = true;
                input_event_t ev = INPUT_OK_LONG;
                xQueueSend(s_queue, &ev, 0);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(5) > 0 ? pdMS_TO_TICKS(5) : 1);
    }
}

void input_init(void) {
    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << PIN_ENC_A) | (1ULL << PIN_ENC_B) |
                        (1ULL << PIN_BTN_OK) | (1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&in_cfg);

    s_queue = xQueueCreate(32, sizeof(input_event_t));
    xTaskCreate(input_task, "mb-input", 3072, NULL, 5, NULL);
}

input_event_t input_poll(uint32_t timeout_ms) {
    input_event_t ev = INPUT_NONE;
    if (s_queue) {
        xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(timeout_ms));
    }
    return ev;
}

void input_wait_release_all(void) {
    int64_t start = esp_timer_get_time();
    while ((esp_timer_get_time() - start) < 2000000) {
        if (gpio_get_level(PIN_BTN_OK) == 1 &&
            gpio_get_level(PIN_BTN_A) == 1 &&
            gpio_get_level(PIN_BTN_B) == 1) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_queue) {
        xQueueReset(s_queue);
    }
}
