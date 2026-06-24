#pragma once

#include <stdint.h>
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    gpio_num_t trig;
    gpio_num_t echo;
} ultrasonic_t;

void ultrasonic_init(const ultrasonic_t *sensor);

/* Returns distance in meters; NAN if timeout (no echo within ~4 m). */
float ultrasonic_measure_m(const ultrasonic_t *sensor);

#ifdef __cplusplus
}
#endif
