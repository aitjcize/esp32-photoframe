#ifndef BOARD_HAL_BATTERY_ADC_H
#define BOARD_HAL_BATTERY_ADC_H

#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#ifdef __cplusplus
extern "C" {
#endif

// Configuration for measuring battery voltage through a resistor divider on an
// ESP32 ADC channel, optionally gated by a load-switch enable pin. Shared by
// every board that reads the battery this way (reTerminal E1002/E1004, XIAO
// EE02/EE04) so the calibration/averaging logic lives in one place.
typedef struct {
    adc_unit_t unit;        // ADC unit, e.g. ADC_UNIT_1
    adc_channel_t channel;  // ADC channel, e.g. ADC_CHANNEL_0
    adc_atten_t atten;      // attenuation, e.g. ADC_ATTEN_DB_12
    int enable_pin;         // load-switch enable GPIO (driven high to measure), or -1
    int settle_ms;          // delay after enabling the switch before sampling
    int samples;            // ADC samples averaged per read (>=1)
    float divider;          // voltage-divider ratio, e.g. 2.0
    float cal_scale;        // per-unit multimeter correction (1.0 = none)
} battery_adc_config_t;

// A board's battery reader, in static storage: it outlives battery_adc_destroy()
// for tasks that still ask while the frame goes to sleep.
typedef struct {
    SemaphoreHandle_t mutex;  // one read at a time: each turns the load switch off again
    struct battery_adc_unit *unit;
} battery_adc_t;

// Create an ADC oneshot unit/channel with eFuse calibration.
//
// The enable pin (if any) must already be configured as an output by the caller;
// this helper only toggles its level during a read.
//
// Call once, before other tasks read the battery.
//
// @param cfg Configuration (copied internally).
// @param out The board's reader. Reads give -1 if this fails.
// @return ESP_OK on success, error code otherwise.
esp_err_t battery_adc_create(const battery_adc_config_t *cfg, battery_adc_t *out);

// Read battery voltage in millivolts (divider and cal_scale applied).
//
// Enables the load switch, waits settle_ms, averages samples, converts via the
// eFuse calibration (or a linear estimate if calibration was unavailable), then
// disables the load switch. Any task may call it: reads wait for each other.
//
// @return Battery voltage in mV, or -1 on failure and after battery_adc_destroy().
int battery_adc_read_mv(battery_adc_t *battery);

// Tear down the ADC unit + calibration scheme, after any read in progress.
// Later reads leave the load switch alone, so it can be latched off for sleep.
void battery_adc_destroy(battery_adc_t *battery);

#ifdef __cplusplus
}
#endif

#endif  // BOARD_HAL_BATTERY_ADC_H
