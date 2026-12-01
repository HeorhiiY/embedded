idf_component_register(SRCS "main.c" "tests.c"
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c
                       REQUIRES vl53l1x_uld fan encoder
                       INCLUDE_DIRS "")
