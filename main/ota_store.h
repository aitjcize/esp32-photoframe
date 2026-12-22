#pragma once

#include "ota_manager.h"

// Caller holds the OTA mutex after initialization. Only the offer survives
// sleep. The install URL must always come from a fresh check.
void ota_store_load(ota_status_t *status);
esp_err_t ota_store_save_offer(const ota_status_t *status);
esp_err_t ota_store_switch(bool dev);
