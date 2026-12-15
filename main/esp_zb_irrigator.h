/*
 * Irrigator — ESP32-C6 Zigbee Router
 * Porting of ESPHome `irrigator.yaml` to ESP-IDF native Zigbee.
 */
#pragma once

#include "esp_zigbee_core.h"

/* Zigbee configuration */
#define INSTALLCODE_POLICY_ENABLE       false
#define ED_AGING_TIMEOUT                ESP_ZB_ED_AGING_TIMEOUT_64MIN
#define ED_KEEP_ALIVE                   3000
#define ESP_ZB_PRIMARY_CHANNEL_MASK     ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK

/* Zigbee endpoints */
#define HA_EP_PUMP1     10
#define HA_EP_PUMP2     11
#define HA_EP_TANK1     12
#define HA_EP_TANK2     13

/* OTA Upgrade (client) — the genOta cluster lives on the pump1 endpoint.
   manufacturer/image-type must match the .ota file generated for Z2M. */
#define OTA_FILE_VERSION        0x01000001  /* running firmware version (1.0.0.1: tank1 median, tank2 off) */
#define OTA_MANUFACTURER        0x131B      /* must match .ota header */
#define OTA_IMAGE_TYPE          0x1011      /* product image id */
#define OTA_HW_VERSION          0x0101
#define OTA_MAX_DATA_SIZE       223         /* max OTA block payload */

/* GPIO mapping — same as ESPHome irrigator.yaml */
#define PUMP1_GPIO          19      /* Pompa 1 — relay/MOSFET */
#define PUMP2_GPIO          20      /* Pompa 2 — relay/MOSFET */

#define TANK1_TRIG_GPIO     23      /* HC-SR04 #1 trigger */
#define TANK1_ECHO_GPIO     22      /* HC-SR04 #1 echo */
#define TANK2_TRIG_GPIO     17      /* HC-SR04 #2 trigger */
#define TANK2_ECHO_GPIO     16      /* HC-SR04 #2 echo */

#define RF_ENABLE_GPIO      3       /* LOW = enable antenna selector */
#define ANTENNA_GPIO        14      /* HIGH = external antenna */

#define BUTTON_GPIO         9       /* boot button — hold 3s to re-pair */

/* Tank geometry (tank1) — from ESPHome yaml */
#define TANK1_HEIGHT_M      0.535f  /* sensor mounted at 53.5 cm */
#define TANK1_SIDE_CM       35.0f   /* square base, internal */
#define TANK1_MIN_DIST_M    0.03f   /* closer echoes are bogus (HC-SR04 min ~2 cm) */
#define TANK2_ENABLED       0       /* tank2 sensor not mounted: skip it (endpoint 13 kept) */

/* Pump safety: auto-off after this many ms (30 min) */
#define PUMP_MAX_ON_MS      (30UL * 60UL * 1000UL)

/* Tank reporting interval (yaml number: update_int), seconds */
#define DEFAULT_INTERVAL_S  30
#define MIN_INTERVAL_S      5
#define MAX_INTERVAL_S      900

#define ESP_ZB_ZR_CONFIG()                                          \
    {                                                               \
        .esp_zb_role = ESP_ZB_DEVICE_TYPE_ROUTER,                   \
        .install_code_policy = INSTALLCODE_POLICY_ENABLE,           \
        .nwk_cfg.zczr_cfg = {                                       \
            .max_children = 10,                                     \
        },                                                          \
    }

#define ESP_ZB_DEFAULT_RADIO_CONFIG()                           \
    {                                                           \
        .radio_mode = RADIO_MODE_NATIVE,                        \
    }

#define ESP_ZB_DEFAULT_HOST_CONFIG()                            \
    {                                                           \
        .host_connection_mode = HOST_CONNECTION_MODE_NONE,      \
    }
