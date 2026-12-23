set(srcs "")
if(CONFIG_EP_DRIVER_SSD1677)
    list(APPEND srcs "src/driver_ssd1677.c")
endif()

idf_component_register(
    SRCS "${srcs}"
    REQUIRES esp_driver_gpio esp_driver_spi esp_pm epaper
)
