# Shared helpers: battery-voltage ADC for the ADC-based boards, SD power
# cycling for the boards with a switched card rail, the battery percentage.
set(SRCS "src/battery_adc.c" "src/battery_percent.c" "src/sd_power.c")

set(PRIV_REQS
    charger_driver_sy6974b
    epaper_driver_ed2208_gca
    epaper_driver_ed2208_nca
    epaper_driver_hx8717
    epaper_driver_it8951
    epaper_driver_ssd1677
    epaper_driver_uc8179
    esp_driver_i2c
    esp_driver_rmt
    esp_driver_spi
    esp_driver_uart
    esp_partition
    spi_flash
    pmic_driver_axp2101
    rtc_driver_pcf85063
    rtc_driver_pcf8563
    sdcard
    sensor_driver_sht3x
    sensor_driver_sht40
    sensor_driver_shtc3
    touch_driver_gt911
)

if(CONFIG_BOARD_DRIVER_WAVESHARE_PHOTOPAINTER_73)
    list(APPEND SRCS "src/driver_waveshare_photopainter_73.c")
elseif(CONFIG_BOARD_DRIVER_WAVESHARE_EPAPER_133E6)
    list(APPEND SRCS "src/driver_waveshare_epaper_133e6.c")
elseif(CONFIG_BOARD_DRIVER_BLOOMIN8_133_GEN1)
    list(APPEND SRCS "src/driver_bloomin8_133_gen1.c")
elseif(CONFIG_BOARD_DRIVER_BLOOMIN8_133_GEN2)
    list(APPEND SRCS "src/n32_proto.c" "src/driver_bloomin8_133_gen2.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE02)
    list(APPEND SRCS "src/driver_seeedstudio_xiao_ee02.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE03)
    list(APPEND SRCS "src/driver_seeedstudio_xiao_ee03.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE04)
    list(APPEND SRCS "src/xiao_ee04_ee05.c" "src/driver_seeedstudio_xiao_ee04.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE05)
    list(APPEND SRCS "src/xiao_ee04_ee05.c" "src/driver_seeedstudio_xiao_ee05.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1001 OR CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1002)
    # The E1001 is the E1002 board with a different panel
    list(APPEND SRCS "src/driver_seeedstudio_reterminal_e1002.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1003)
    list(APPEND SRCS "src/driver_seeedstudio_reterminal_e1003.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1004)
    list(APPEND SRCS "src/driver_seeedstudio_reterminal_e1004.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_STICKY)
    list(APPEND SRCS "src/driver_seeedstudio_reterminal_sticky.c")
elseif(CONFIG_BOARD_DRIVER_M5STACK_M5PAPER_V11)
    list(APPEND SRCS "src/driver_m5stack_m5paper_v11.c")
elseif(CONFIG_BOARD_DRIVER_GENERIC_ESP32S3)
    list(APPEND SRCS "src/driver_generic_esp32s3.c")
elseif(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_ESP32C5)
    list(APPEND SRCS "src/driver_seeedstudio_xiao_esp32c5.c")
elseif(CONFIG_BOARD_DRIVER_PAPERLESSPAPER_OPENPAPER7)
    list(APPEND SRCS "src/driver_paperlesspaper_openpaper7.c")
elseif(CONFIG_BOARD_DRIVER_PICPAK)
    list(APPEND SRCS "src/driver_picpak.c")
endif()

idf_component_register(
    SRCS "${SRCS}"
    INCLUDE_DIRS "include"
    # esp_driver_usb_serial_jtag is registered on every target (with no sources
    # on chips without the peripheral, e.g. the ESP32), so require it
    # unconditionally. Kconfig values such as CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
    # are not visible during IDF's early requirement expansion, so a conditional
    # here silently drops it and breaks the S3 boards that detect USB through it.
    REQUIRES esp_timer driver esp_adc esp_driver_gpio esp_driver_usb_serial_jtag epaper sensor
    PRIV_REQUIRES ${PRIV_REQS}
)
