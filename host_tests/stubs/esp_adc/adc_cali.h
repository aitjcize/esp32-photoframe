#pragma once

#include "esp_err.h"

typedef void *adc_cali_handle_t;

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t cali, int raw, int *mv);
#ifdef __cplusplus
}
#endif
