#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "ha/esp_zigbee_ha_standard.h"
#include "esp_check.h"
#include "esp_ota_ops.h"
#include <stdlib.h>

#include "esp_zb_irrigator.h"
#include "pump_driver.h"
#include "ultrasonic.h"

#define TAG "IRRIGATOR"
#define STEERING_TIMEOUT_US  (60LL * 1000000LL)

static int64_t steering_start_time = 0;

/* Tank reporting interval (seconds), writable via Analog Output on EP TANK1. */
static volatile uint16_t update_interval_s = DEFAULT_INTERVAL_S;

static const ultrasonic_t tank1 = { .trig = TANK1_TRIG_GPIO, .echo = TANK1_ECHO_GPIO };
static const ultrasonic_t tank2 __attribute__((unused)) = { .trig = TANK2_TRIG_GPIO, .echo = TANK2_ECHO_GPIO };

/* ---------------- GPIO bring-up: antenna + button ---------------- */
static void configure_static_gpios(void)
{
    gpio_config_t out_conf = {
        .pin_bit_mask = (1ULL << RF_ENABLE_GPIO) | (1ULL << ANTENNA_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&out_conf);
    gpio_set_level(RF_ENABLE_GPIO, 0);      /* LOW = enable antenna selector */
    gpio_set_level(ANTENNA_GPIO, 1);        /* HIGH = external antenna */

    gpio_config_t btn_conf = {
        .pin_bit_mask = (1ULL << BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_conf);
}

/* ---------------- Zigbee commissioning callbacks ---------------- */
static void bdb_start_top_level_commissioning_cb(uint8_t mode_mask)
{
    esp_err_t err = esp_zb_bdb_start_top_level_commissioning(mode_mask);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "bdb_start_top_level_commissioning failed: %s", esp_err_to_name(err));
    }
}

/* ---------------- Attribute handler: pump on/off ---------------- */
static esp_err_t zb_attribute_handler(const esp_zb_zcl_set_attr_value_message_t *message)
{
    ESP_RETURN_ON_FALSE(message, ESP_FAIL, TAG, "Empty message");
    ESP_RETURN_ON_FALSE(message->info.status == ESP_ZB_ZCL_STATUS_SUCCESS, ESP_ERR_INVALID_ARG,
                        TAG, "Bad status %d", message->info.status);

    /* Pump on/off */
    if (message->info.cluster == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF &&
        message->attribute.id == ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID &&
        message->attribute.data.type == ESP_ZB_ZCL_ATTR_TYPE_BOOL) {
        bool on = message->attribute.data.value ? *(bool *)message->attribute.data.value : false;
        switch (message->info.dst_endpoint) {
            case HA_EP_PUMP1: pump_driver_set_state(PUMP_1, on); break;
            case HA_EP_PUMP2: pump_driver_set_state(PUMP_2, on); break;
            default: break;
        }
        return ESP_OK;
    }

    /* Tank reporting interval (Analog Output present-value, seconds) */
    if (message->info.cluster == ESP_ZB_ZCL_CLUSTER_ID_ANALOG_OUTPUT &&
        message->attribute.id == ESP_ZB_ZCL_ATTR_ANALOG_OUTPUT_PRESENT_VALUE_ID &&
        message->attribute.data.type == ESP_ZB_ZCL_ATTR_TYPE_SINGLE &&
        message->attribute.data.value) {
        float v = *(float *)message->attribute.data.value;
        if (v < MIN_INTERVAL_S) v = MIN_INTERVAL_S;
        if (v > MAX_INTERVAL_S) v = MAX_INTERVAL_S;
        update_interval_s = (uint16_t)v;
        ESP_LOGI(TAG, "Update interval set to %u s", update_interval_s);
        return ESP_OK;
    }

    return ESP_OK;
}

/* ---------------- OTA upgrade (Zigbee genOta client) ---------------- */
static const esp_partition_t *ota_partition = NULL;
static esp_ota_handle_t       ota_handle    = 0;
static uint32_t               ota_received  = 0;
static uint32_t               ota_total     = 0;

static esp_err_t zb_ota_value_handler(esp_zb_zcl_ota_upgrade_value_message_t msg)
{
    esp_err_t ret = ESP_OK;
    if (msg.info.status != ESP_ZB_ZCL_STATUS_SUCCESS) return ESP_FAIL;

    switch (msg.upgrade_status) {
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_START:
        ota_partition = esp_ota_get_next_update_partition(NULL);
        ESP_RETURN_ON_FALSE(ota_partition, ESP_FAIL, TAG, "No OTA partition");
        ret = esp_ota_begin(ota_partition, OTA_SIZE_UNKNOWN, &ota_handle);
        ota_received = 0;
        ota_total = msg.ota_header.image_size;
        ESP_LOGI(TAG, "OTA start -> %s, image %lu bytes",
                 ota_partition->label, (unsigned long)ota_total);
        break;
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE:
        if (msg.payload_size && msg.payload) {
            const uint8_t *p = msg.payload;
            uint32_t n = msg.payload_size;
            /* The stack hands over everything after the OTA file header, i.e. a standard image
               starts with the 6-byte sub-element header (tag u16 + length u32) before the app.
               1.0.0.0 wrote it into flash -> esp_ota_write rejected it (INVALID_IMAGE).
               Skip it if present; a raw image (first byte 0xE9) is written as is. */
            if (ota_received == 0 && n >= 6 && p[0] != 0xE9) {
                ESP_LOGI(TAG, "OTA sub-element tag 0x%04x len %lu", p[0] | (p[1] << 8),
                         (unsigned long)(p[2] | (p[3] << 8) | (p[4] << 16) | ((uint32_t)p[5] << 24)));
                p += 6; n -= 6;
                ota_received += 6;
            }
            if (n) ret = esp_ota_write(ota_handle, p, n);
            ota_received += n;
        }
        break;
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_APPLY:
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_CHECK:
        break;
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_FINISH:
        ESP_LOGI(TAG, "OTA received %lu bytes, finalizing", (unsigned long)ota_received);
        pump_driver_all_off();              /* safety: never reboot with a pump ON */
        ret = esp_ota_end(ota_handle);
        if (ret == ESP_OK) ret = esp_ota_set_boot_partition(ota_partition);
        ota_handle = 0;
        if (ret == ESP_OK) {
            ESP_LOGW(TAG, "OTA OK — rebooting in 3 s");
            esp_zb_scheduler_alarm((esp_zb_callback_t)esp_restart, 0, 3000);
        } else {
            ESP_LOGE(TAG, "OTA finalize failed: %s", esp_err_to_name(ret));
        }
        break;
    case ESP_ZB_ZCL_OTA_UPGRADE_STATUS_ABORT:
        ESP_LOGW(TAG, "OTA aborted");
        if (ota_handle) { esp_ota_abort(ota_handle); ota_handle = 0; }
        break;
    default:
        break;
    }
    return ret;
}

static esp_err_t zb_action_handler(esp_zb_core_action_callback_id_t cb_id, const void *msg)
{
    switch (cb_id) {
    case ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID:
        return zb_attribute_handler((esp_zb_zcl_set_attr_value_message_t *)msg);
    case ESP_ZB_CORE_OTA_UPGRADE_VALUE_CB_ID:
        return zb_ota_value_handler(*(esp_zb_zcl_ota_upgrade_value_message_t *)msg);
    default:
        ESP_LOGW(TAG, "Unhandled action 0x%x", cb_id);
        return ESP_OK;
    }
}

/* ---------------- Signal handler (steering / reboot) ---------------- */
void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal_struct)
{
    uint32_t *p_sg_p     = signal_struct->p_app_signal;
    esp_err_t err_status = signal_struct->esp_err_status;
    esp_zb_app_signal_type_t sig_type = *p_sg_p;

    switch (sig_type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        ESP_LOGI(TAG, "Initialize Zigbee stack");
        esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION);
        break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
        if (err_status == ESP_OK) {
            if (esp_zb_bdb_is_factory_new()) {
                ESP_LOGI(TAG, "Factory new, starting steering (60s)...");
                steering_start_time = esp_timer_get_time();
                esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_STEERING);
            } else {
                ESP_LOGI(TAG, "Rebooted, rejoining...");
                esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_STEERING);
            }
        } else {
            ESP_LOGW(TAG, "Init failed (%s), factory reset", esp_err_to_name(err_status));
            esp_zb_factory_reset();
        }
        break;
    case ESP_ZB_ZDO_SIGNAL_LEAVE:
        /* Network-loss safety: the device left/was kicked off the mesh.
           ESPHome forced both pumps off when WiFi dropped — same idea here. */
        ESP_LOGW(TAG, "Left network — forcing pumps OFF (safety)");
        pump_driver_all_off();
        break;
    case ESP_ZB_BDB_SIGNAL_STEERING:
        if (err_status == ESP_OK) {
            ESP_LOGI(TAG, "Joined network, PAN 0x%04hx, ch %d, short 0x%04hx",
                     esp_zb_get_pan_id(), esp_zb_get_current_channel(),
                     esp_zb_get_short_address());
        } else {
            int64_t elapsed = esp_timer_get_time() - steering_start_time;
            if (elapsed < STEERING_TIMEOUT_US) {
                ESP_LOGI(TAG, "Steering retry (%llds)", elapsed / 1000000LL);
                esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_top_level_commissioning_cb,
                                       ESP_ZB_BDB_MODE_NETWORK_STEERING, 1000);
            } else {
                ESP_LOGI(TAG, "Steering timeout — hold button 3s to retry");
            }
        }
        break;
    default:
        ESP_LOGI(TAG, "ZDO signal: %s (0x%x), %s",
                 esp_zb_zdo_signal_to_string(sig_type), sig_type,
                 esp_err_to_name(err_status));
        break;
    }
}

/* ---------------- Button task ---------------- */
static void button_task(void *arg)
{
    int hold = 0;
    while (1) {
        if (gpio_get_level(BUTTON_GPIO) == 0) {
            if (++hold == 30) {
                ESP_LOGI(TAG, "Button 3s: re-steering");
                steering_start_time = esp_timer_get_time();
                esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_top_level_commissioning_cb,
                                       ESP_ZB_BDB_MODE_NETWORK_STEERING, 0);
            }
        } else {
            hold = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* esp-zigbee-lib 1.0.9 has no esp_zb_lock_acquire(). To update attributes
   safely from housekeeping_task we stash the values and defer the actual
   ZCL write into the Zigbee stack context via esp_zb_scheduler_alarm(),
   which runs the callback on the stack task. */
static volatile float pub_tank1_liters;
static volatile float pub_tank2_dist;
static volatile bool  pub_tank1_pending;
static volatile bool  pub_tank2_pending;

static void zb_publish_cb(uint8_t param)
{
    (void)param;
    if (pub_tank1_pending) {
        float v = pub_tank1_liters;
        esp_zb_zcl_set_attribute_val(HA_EP_TANK1, ESP_ZB_ZCL_CLUSTER_ID_ANALOG_INPUT,
                                     ESP_ZB_ZCL_CLUSTER_SERVER_ROLE,
                                     ESP_ZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID, &v, false);
        pub_tank1_pending = false;
    }
    if (pub_tank2_pending) {
        float v = pub_tank2_dist;
        esp_zb_zcl_set_attribute_val(HA_EP_TANK2, ESP_ZB_ZCL_CLUSTER_ID_ANALOG_INPUT,
                                     ESP_ZB_ZCL_CLUSTER_SERVER_ROLE,
                                     ESP_ZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID, &v, false);
        pub_tank2_pending = false;
    }
}

/* tank1 volume from distance (ESPHome lambda):
   level_cm = max((height_max - distance) * 100, 0)
   liters   = (side * side * level_cm) / 1000 */
static float tank1_liters(float distance_m)
{
    float level_cm = (TANK1_HEIGHT_M - distance_m) * 100.0f;
    if (level_cm < 0.0f) level_cm = 0.0f;
    return (TANK1_SIDE_CM * TANK1_SIDE_CM * level_cm) / 1000.0f;
}

/* Tank1 samples of the current interval. The old mean was pulled by single bad echoes
   (HC-SR04 early reflections / busy-wait preempted by the radio): +-1.2 L jumps in HA.
   Now: drop out-of-range distances, publish the MEDIAN. Static: up to MAX_INTERVAL_S floats. */
static float tank1_samples[MAX_INTERVAL_S];

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

/* ---------------- Sensor / safety task (1 Hz) ---------------- */
static void housekeeping_task(void *arg)
{
    ultrasonic_init(&tank1);
#if TANK2_ENABLED
    ultrasonic_init(&tank2);
#endif

    int   tank1_count = 0;
    float tank2_last = NAN;     /* most recent distance */
    int   elapsed_s = 0;

    while (1) {
        pump_driver_tick();

        float d1 = ultrasonic_measure_m(&tank1);
        if (!isnan(d1) && d1 >= TANK1_MIN_DIST_M && d1 <= TANK1_HEIGHT_M + 0.05f
            && tank1_count < MAX_INTERVAL_S) {
            tank1_samples[tank1_count++] = tank1_liters(d1);
        }
#if TANK2_ENABLED
        float d2 = ultrasonic_measure_m(&tank2);
        if (!isnan(d2)) { tank2_last = d2; }
#endif

        if (++elapsed_s >= update_interval_s) {
            bool publish = false;
            if (tank1_count > 0) {
                qsort(tank1_samples, tank1_count, sizeof(float), cmp_float);
                float liters = (tank1_count % 2) ? tank1_samples[tank1_count / 2]
                    : 0.5f * (tank1_samples[tank1_count / 2 - 1] + tank1_samples[tank1_count / 2]);
                ESP_LOGI(TAG, "Tank1 -> %.1f L (median of %d)", liters, tank1_count);
                pub_tank1_liters = liters;
                pub_tank1_pending = true;
                publish = true;
            }
            if (!isnan(tank2_last)) {
                ESP_LOGI(TAG, "Tank2 -> %.3f m", tank2_last);
                pub_tank2_dist = tank2_last;
                pub_tank2_pending = true;
                publish = true;
            }
            if (publish) {
                esp_zb_scheduler_alarm(zb_publish_cb, 0, 0);
            }
            tank1_count = 0;
            elapsed_s = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ---------------- Cluster / endpoint helpers ---------------- */
/* ZCL char strings are length-prefixed (byte 0 = length). */
static esp_zb_attribute_list_t *create_basic_cluster(void)
{
    static uint8_t zcl_version  = 3;
    static uint8_t power_source = 1;     /* 1 = mains */
    static uint8_t manufacturer[] = {6, 'r', 'i', 'k', 'y', 'r', 'u'};
    static uint8_t model_id[] = {18, 'E', 'S', 'P', '3', '2', '-', 'C', '6', '_',
                                 'i', 'r', 'r', 'i', 'g', 'a', 't', 'o', 'r'};

    esp_zb_attribute_list_t *basic = esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_BASIC);
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_ZCL_VERSION_ID, &zcl_version);
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_POWER_SOURCE_ID, &power_source);
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, &manufacturer[0]);
    esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, &model_id[0]);
    return basic;
}

/* genOta client cluster — lets Z2M push firmware over Zigbee. */
static void add_ota_client_cluster(esp_zb_cluster_list_t *list)
{
    esp_zb_ota_cluster_cfg_t ota_cfg = {
        .ota_upgrade_file_version   = OTA_FILE_VERSION,
        .ota_upgrade_manufacturer   = OTA_MANUFACTURER,
        .ota_upgrade_image_type     = OTA_IMAGE_TYPE,
        .ota_upgrade_downloaded_file_ver = OTA_FILE_VERSION,
    };
    esp_zb_attribute_list_t *ota = esp_zb_ota_cluster_create(&ota_cfg);

    esp_zb_zcl_ota_upgrade_client_variable_t var = {
        .timer_query   = ESP_ZB_ZCL_OTA_UPGRADE_QUERY_TIMER_COUNT_DEF,
        .hw_version    = OTA_HW_VERSION,
        .max_data_size = OTA_MAX_DATA_SIZE,
    };
    uint16_t srv_addr = 0xffff;   /* discovered at runtime */
    uint8_t  srv_ep   = 0xff;
    esp_zb_ota_cluster_add_attr(ota, ESP_ZB_ZCL_ATTR_OTA_UPGRADE_CLIENT_DATA_ID, &var);
    esp_zb_ota_cluster_add_attr(ota, ESP_ZB_ZCL_ATTR_OTA_UPGRADE_SERVER_ADDR_ID, &srv_addr);
    esp_zb_ota_cluster_add_attr(ota, ESP_ZB_ZCL_ATTR_OTA_UPGRADE_SERVER_ENDPOINT_ID, &srv_ep);

    esp_zb_cluster_list_add_ota_cluster(list, ota, ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
}

static esp_zb_cluster_list_t *create_pump_cluster_list(bool with_ota)
{
    esp_zb_on_off_cluster_cfg_t on_off_cfg = {
        .on_off = ESP_ZB_ZCL_ON_OFF_ON_OFF_DEFAULT_VALUE,
    };
    esp_zb_attribute_list_t *on_off = esp_zb_on_off_cluster_create(&on_off_cfg);

    esp_zb_cluster_list_t *list = esp_zb_zcl_cluster_list_create();
    esp_zb_cluster_list_add_basic_cluster(list, create_basic_cluster(), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_cluster_list_add_on_off_cluster(list, on_off, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    if (with_ota) add_ota_client_cluster(list);
    return list;
}

/* Tank endpoint: Analog Input (present-value = liters or distance).
   tank1's endpoint also carries an Analog Output exposing the writable
   reporting interval (update_interval, 5–900 s). */
static esp_zb_cluster_list_t *create_tank_cluster_list(bool with_interval)
{
    esp_zb_cluster_list_t *list = esp_zb_zcl_cluster_list_create();
    esp_zb_cluster_list_add_basic_cluster(list, create_basic_cluster(), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    esp_zb_analog_input_cluster_cfg_t ai_cfg = {
        .out_of_service = 0,
        .present_value  = 0.0f,
        .status_flags   = 0,
    };
    esp_zb_attribute_list_t *ai = esp_zb_analog_input_cluster_create(&ai_cfg);
    esp_zb_cluster_list_add_analog_input_cluster(list, ai, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);

    if (with_interval) {
        esp_zb_analog_output_cluster_cfg_t ao_cfg = {
            .out_of_service = 0,
            .present_value  = (float)DEFAULT_INTERVAL_S,
            .status_flags   = 0,
        };
        esp_zb_attribute_list_t *ao = esp_zb_analog_output_cluster_create(&ao_cfg);
        esp_zb_cluster_list_add_analog_output_cluster(list, ao, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    }
    return list;
}

/* ---------------- Zigbee main task ---------------- */
static void esp_zb_task(void *arg)
{
    ESP_LOGI(TAG, "Init Zigbee stack as Router...");
    esp_zb_cfg_t zb_nwk_cfg = ESP_ZB_ZR_CONFIG();
    esp_zb_init(&zb_nwk_cfg);

    esp_zb_ep_list_t *ep_list = esp_zb_ep_list_create();
    esp_zb_ep_list_add_ep(ep_list, create_pump_cluster_list(true), HA_EP_PUMP1,
                          ESP_ZB_AF_HA_PROFILE_ID, ESP_ZB_HA_ON_OFF_OUTPUT_DEVICE_ID);
    esp_zb_ep_list_add_ep(ep_list, create_pump_cluster_list(false), HA_EP_PUMP2,
                          ESP_ZB_AF_HA_PROFILE_ID, ESP_ZB_HA_ON_OFF_OUTPUT_DEVICE_ID);

    /* Tank 1 — liters (Analog Input) + writable update interval (Analog Output). */
    esp_zb_ep_list_add_ep(ep_list, create_tank_cluster_list(true), HA_EP_TANK1,
                          ESP_ZB_AF_HA_PROFILE_ID, ESP_ZB_HA_SIMPLE_SENSOR_DEVICE_ID);
    /* Tank 2 — distance in meters (Analog Input). */
    esp_zb_ep_list_add_ep(ep_list, create_tank_cluster_list(false), HA_EP_TANK2,
                          ESP_ZB_AF_HA_PROFILE_ID, ESP_ZB_HA_SIMPLE_SENSOR_DEVICE_ID);

    esp_zb_device_register(ep_list);
    esp_zb_core_action_handler_register(zb_action_handler);

    ESP_ERROR_CHECK(esp_zb_start(false));
    esp_zb_main_loop_iteration();
}

/* ---------------- app_main ---------------- */
void app_main(void)
{
    esp_zb_platform_config_t config = {
        .radio_config = ESP_ZB_DEFAULT_RADIO_CONFIG(),
        .host_config = ESP_ZB_DEFAULT_HOST_CONFIG(),
    };

    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_zb_platform_config(&config));

    configure_static_gpios();
    pump_driver_init();

    xTaskCreate(button_task, "button", 4096, NULL, 10, NULL);
    xTaskCreate(housekeeping_task, "housekeeping", 4096, NULL, 5, NULL);
    xTaskCreate(esp_zb_task, "zigbee_main", 4096, NULL, 5, NULL);
}
