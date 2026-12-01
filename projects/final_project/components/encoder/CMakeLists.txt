idf_component_register(
    SRCS "encoder.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_pcnt   # IDF ≥ 5.3 split drivers
)
