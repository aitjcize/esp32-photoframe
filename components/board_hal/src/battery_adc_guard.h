#pragma once

#include "battery_adc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// Hold the mutex across the entire divider pulse, including the settling delay.
typedef struct {
    SemaphoreHandle_t mutex;
    battery_adc_t *adc;
} battery_adc_guard_t;

static inline int battery_adc_guard_read_mv(battery_adc_guard_t *guard)
{
    xSemaphoreTake(guard->mutex, portMAX_DELAY);
    int mv = guard->adc ? battery_adc_read_mv(guard->adc) : -1;
    xSemaphoreGive(guard->mutex);
    return mv;
}

// Drain any in-flight read before latching the divider off for sleep.
// Keep the mutex alive for callers arriving during shutdown.
static inline void battery_adc_guard_close(battery_adc_guard_t *guard)
{
    xSemaphoreTake(guard->mutex, portMAX_DELAY);
    battery_adc_destroy(guard->adc);
    guard->adc = NULL;
    xSemaphoreGive(guard->mutex);
}
