// Host-test stub for nvs_flash.h: the store itself is in nvs.h.
#pragma once

#include "nvs.h"

#ifdef __cplusplus
extern "C" {
#endif

// The store is always there: initializing it changes nothing
esp_err_t nvs_flash_init(void);

#ifdef __cplusplus
}
#endif
