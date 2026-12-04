#pragma once

#include "cJSON.h"
#include "epaper_panel.h"
#include "esp_err.h"

// Pick the panel this boot drives, from the board's list: the stored choice,
// or the board's default. A frame that had the old "mirror the picture"
// setting on gets the panel that needed it, stored, and the setting is
// dropped. Call after nvs_flash_init() and before board_hal_init().
void panel_store_select(void);

// Remember the panel to drive from the next boot. ESP_ERR_NOT_FOUND if the
// board has no panel with this id.
esp_err_t panel_store_save(const char *id);

// Write the panel this boot drives back after nvs_flash_erase(), so a factory
// reset keeps it
esp_err_t panel_store_keep_after_erase(void);

// Add the panel being driven ("panel": its id) and the board's panels
// ("panels": id, label, display_type and connector of each) to obj
void panel_store_add_json(cJSON *obj);
