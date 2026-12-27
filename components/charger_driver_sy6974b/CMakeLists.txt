idf_component_register(
    SRCS "src/sy6974b.c" "src/sy6974b_setup.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c
)
