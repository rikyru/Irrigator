#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "pump_driver.h"
#include "esp_zb_irrigator.h"

static const char *TAG = "PUMP";

static const gpio_num_t PUMP_GPIOS[PUMP_COUNT] = {
    [PUMP_1] = PUMP1_GPIO,
    [PUMP_2] = PUMP2_GPIO,
};

static bool pump_state[PUMP_COUNT];
static int64_t pump_on_time_us[PUMP_COUNT];

void pump_driver_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << PUMP1_GPIO) | (1ULL << PUMP2_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    for (int i = 0; i < PUMP_COUNT; i++) {
        gpio_set_level(PUMP_GPIOS[i], 0);
        pump_state[i] = false;
        pump_on_time_us[i] = 0;
    }
}

void pump_driver_set_state(pump_id_t id, bool on)
{
    if (id >= PUMP_COUNT) return;
    pump_state[id] = on;
    gpio_set_level(PUMP_GPIOS[id], on ? 1 : 0);
    pump_on_time_us[id] = on ? esp_timer_get_time() : 0;
    ESP_LOGI(TAG, "Pump %d -> %s", id + 1, on ? "ON" : "OFF");
}

bool pump_driver_get_state(pump_id_t id)
{
    if (id >= PUMP_COUNT) return false;
    return pump_state[id];
}

void pump_driver_all_off(void)
{
    for (int i = 0; i < PUMP_COUNT; i++) {
        if (pump_state[i]) {
            ESP_LOGW(TAG, "Forcing pump %d OFF (safety cutoff)", i + 1);
            pump_driver_set_state((pump_id_t)i, false);
        }
    }
}

void pump_driver_tick(void)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < PUMP_COUNT; i++) {
        if (pump_state[i] && pump_on_time_us[i] != 0) {
            int64_t elapsed_ms = (now - pump_on_time_us[i]) / 1000;
            if (elapsed_ms >= (int64_t)PUMP_MAX_ON_MS) {
                ESP_LOGW(TAG, "Pump %d timeout (30 min), forcing OFF", i + 1);
                pump_driver_set_state((pump_id_t)i, false);
            }
        }
    }
}
