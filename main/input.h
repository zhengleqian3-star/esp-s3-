#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    INPUT_NONE = 0,
    INPUT_UP,
    INPUT_DOWN,
    INPUT_OK,
    INPUT_OK_LONG,
    INPUT_BACK,
    INPUT_ALT,
} input_event_t;

void input_init(void);
input_event_t input_poll(uint32_t timeout_ms);
void input_wait_release_all(void);
