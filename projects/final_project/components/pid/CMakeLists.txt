# Plain C, no ESP-IDF dependencies: numbers in, numbers out.
idf_component_register(
    SRCS "pid.c"
    INCLUDE_DIRS "include"
)
