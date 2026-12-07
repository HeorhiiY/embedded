idf_component_register(SRCS "telemetry.c" "main.c" "tests.c"
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_timer
                       REQUIRES vl53l1x_uld fan encoder pid
                       INCLUDE_DIRS "")
