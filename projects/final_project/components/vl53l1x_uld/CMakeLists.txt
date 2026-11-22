idf_component_register(
    SRCS "core/VL53L1X_api.c"
         "core/VL53L1X_calibration.c"
         "platform/vl53l1_platform.c"
    INCLUDE_DIRS "core" "platform"
    REQUIRES esp_driver_i2c        # IDF ≥ 5.3; on 5.0–5.2 use "driver"
)