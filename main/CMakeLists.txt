idf_component_register(
    SRCS
    "esp_zb_irrigator.c"
    "pump_driver.c"
    "ultrasonic.c"
    INCLUDE_DIRS "."
    # `main` only auto-requires everything when REQUIRES is empty; once we
    # list one (app_update, for esp_ota_*) we must list them all.
    REQUIRES
        app_update
        esp_timer
        driver
        nvs_flash
        espressif__esp-zigbee-lib
        espressif__esp-zboss-lib
)
