#include <math.h>
#include "esp_timer.h"
#include "rom/ets_sys.h"
#include "ultrasonic.h"

#define ECHO_TIMEOUT_US     25000   /* ~4 m round-trip */
#define TRIG_PULSE_US       10

void ultrasonic_init(const ultrasonic_t *sensor)
{
    gpio_config_t out_conf = {
        .pin_bit_mask = 1ULL << sensor->trig,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&out_conf);
    gpio_set_level(sensor->trig, 0);

    gpio_config_t in_conf = {
        .pin_bit_mask = 1ULL << sensor->echo,
        .mode = GPIO_MODE_INPUT,
    };
    gpio_config(&in_conf);
}

float ultrasonic_measure_m(const ultrasonic_t *sensor)
{
    gpio_set_level(sensor->trig, 0);
    ets_delay_us(4);
    gpio_set_level(sensor->trig, 1);
    ets_delay_us(TRIG_PULSE_US);
    gpio_set_level(sensor->trig, 0);

    int64_t start = esp_timer_get_time();
    while (gpio_get_level(sensor->echo) == 0) {
        if ((esp_timer_get_time() - start) > ECHO_TIMEOUT_US) return NAN;
    }
    int64_t echo_start = esp_timer_get_time();
    while (gpio_get_level(sensor->echo) == 1) {
        if ((esp_timer_get_time() - echo_start) > ECHO_TIMEOUT_US) return NAN;
    }
    int64_t echo_us = esp_timer_get_time() - echo_start;

    /* Speed of sound ~343 m/s -> 1 us = 0.0343 cm round trip */
    return (float)echo_us * 0.0001715f;     /* m, one-way */
}
