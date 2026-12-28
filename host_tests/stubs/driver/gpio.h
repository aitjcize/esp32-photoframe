// Host-test stub for driver/gpio.h: tests that drive pins define the level
// functions
#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef int gpio_num_t;
typedef struct {
    int mode;
    uint64_t pin_bit_mask;
    int pull_up_en;
    int pull_down_en;
} gpio_config_t;

#define GPIO_MODE_DISABLE 0
#define GPIO_MODE_OUTPUT 1
#define GPIO_MODE_INPUT 2
#define GPIO_PULLUP_ENABLE 1
#ifndef TEST_GPIO_CONFIG
#define gpio_config(cfg) ((void) (cfg), ESP_OK)
#endif
#ifndef TEST_GPIO_HOLD
#define gpio_hold_dis(pin) ((void) (pin))
#define gpio_hold_en(pin) ((void) (pin))
#endif
#define gpio_deep_sleep_hold_en() ((void) 0)
#define gpio_pullup_dis(pin) ((void) (pin))

#ifdef __cplusplus
extern "C" {
#endif
#ifdef TEST_GPIO_HOLD
esp_err_t gpio_hold_dis(gpio_num_t pin);
esp_err_t gpio_hold_en(gpio_num_t pin);
#endif
int gpio_get_level(gpio_num_t pin);
esp_err_t gpio_sleep_sel_dis(gpio_num_t pin);
esp_err_t gpio_set_level(gpio_num_t pin, int level);
#ifdef TEST_GPIO_CONFIG
esp_err_t gpio_config(const gpio_config_t *cfg);
#endif
#ifdef __cplusplus
}
#endif
