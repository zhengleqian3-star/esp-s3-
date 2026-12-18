#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int voltage_mv;
    int percent;
    bool charging;
    bool valid;
} battery_info_t;

void battery_init(void);
void battery_read(battery_info_t *out);
