#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PUMP_1 = 0,
    PUMP_2 = 1,
    PUMP_COUNT
} pump_id_t;

void pump_driver_init(void);
void pump_driver_set_state(pump_id_t id, bool on);
bool pump_driver_get_state(pump_id_t id);

/* Force every pump OFF immediately — used by the network-loss safety
   watchdog (Zigbee equivalent of the ESPHome WiFi-drop cutoff). */
void pump_driver_all_off(void);

/* Called periodically (e.g. every second) to enforce the
   30-minute auto-off safety timer. */
void pump_driver_tick(void);

#ifdef __cplusplus
}
#endif
