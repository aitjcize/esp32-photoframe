#pragma once

#include "board_hal.h"
#include "driver/gpio.h"

// Otherwise automatic light sleep can float the enables between transfers.
static inline esp_err_t bloomin8_retain_power_pins(void)
{
    const gpio_num_t pins[] = {BOARD_HAL_AUX_ENABLE_PIN, BOARD_HAL_EPD_ENABLE_PIN,
                               BOARD_HAL_BT_ENABLE_PIN};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        esp_err_t err = gpio_sleep_sel_dis(pins[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
