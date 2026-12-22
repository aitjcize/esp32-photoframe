# Plays short PCM clips (the chime after a new picture) on boards with a
# speaker. Without CONFIG_HAS_AUDIO the API is there but reports
# ESP_ERR_NOT_SUPPORTED, and esp_codec_dev isn't fetched or linked.
set(PRIV_REQS board_hal esp_driver_gpio esp_driver_i2c esp_driver_i2s)
if(CONFIG_HAS_AUDIO)
    set(SRCS "src/audio_chime_es8311.c")
    list(APPEND PRIV_REQS espressif__esp_codec_dev)
else()
    set(SRCS "src/audio_chime_none.c")
endif()

idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES ${PRIV_REQS}
)
