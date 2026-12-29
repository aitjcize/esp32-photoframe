// Host-test stub: test_wake_scheduler_rtc.cpp defines these
#pragma once

#include <stdint.h>

#include "esp_err.h"

#define ESP_SLEEP_WAKEUP_EXT0 2
#define ESP_SLEEP_WAKEUP_EXT1 3
#define ESP_SLEEP_WAKEUP_TIMER 4
#define ESP_SLEEP_WAKEUP_GPIO 7

uint32_t esp_sleep_get_wakeup_causes(void);
esp_err_t esp_sleep_enable_timer_wakeup(uint64_t us);
void esp_deep_sleep_start(void);
