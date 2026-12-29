set(srcs "")
if(CONFIG_EP_DRIVER_HX8717)
    list(APPEND srcs "src/driver_hx8717.c")
endif()

idf_component_register(
    SRCS "${srcs}"
    REQUIRES driver esp_driver_gpio esp_driver_spi epaper
)
