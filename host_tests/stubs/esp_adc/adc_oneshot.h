#pragma once

// The parts of the ADC driver battery_adc.c uses. The test defines the functions.
#include "esp_err.h"

typedef int adc_unit_t;
typedef int adc_channel_t;
typedef int adc_atten_t;
typedef struct adc_oneshot_unit *adc_oneshot_unit_handle_t;

typedef struct {
    adc_unit_t unit_id;
    int clk_src;
} adc_oneshot_unit_init_cfg_t;

typedef struct {
    int bitwidth;
    adc_atten_t atten;
} adc_oneshot_chan_cfg_t;

#define ADC_DIGI_CLK_SRC_DEFAULT 0
#define ADC_BITWIDTH_DEFAULT 0

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *cfg,
                               adc_oneshot_unit_handle_t *out);
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, adc_channel_t channel,
                                     const adc_oneshot_chan_cfg_t *cfg);
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, adc_channel_t channel, int *raw);
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t unit);
#ifdef __cplusplus
}
#endif
