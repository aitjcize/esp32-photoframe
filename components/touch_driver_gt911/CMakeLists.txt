idf_component_register(
    SRCS "src/gt911.c" "src/gt911_sleep.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c esp_driver_gpio
)
