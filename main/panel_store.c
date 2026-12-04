#include "panel_store.h"

#include <stdio.h>
#include <string.h>

#include "board_hal.h"
#include "config.h"
#include "epaper.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "panel_hint.h"

static const char *TAG = "panel_store";

#define PANEL_ID_MAX_LEN 32

static bool read_legacy_mirror(void)
{
    nvs_handle_t handle;
    uint8_t mirror = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, NVS_DISPLAY_MIRROR_KEY, &mirror);
        nvs_close(handle);
    }
    return mirror != 0;
}

static void erase_legacy_mirror(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        if (nvs_erase_key(handle, NVS_DISPLAY_MIRROR_KEY) == ESP_OK) {
            nvs_commit(handle);
        }
        nvs_close(handle);
    }
}

static void forget_image_etag(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        if (nvs_erase_key(handle, NVS_IMAGE_ETAG_KEY) == ESP_OK) {
            nvs_commit(handle);
        }
        nvs_close(handle);
    }
}

static esp_err_t write_id(const char *id)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_PANEL_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(handle, NVS_PANEL_ID_KEY, id);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

void panel_store_select(void)
{
    size_t count = 0;
    const epaper_panel_t *const *panels = board_hal_get_panels(&count);

    char stored[PANEL_ID_MAX_LEN] = "";
    nvs_handle_t handle;
    if (nvs_open(NVS_PANEL_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        size_t len = sizeof(stored);
        if (nvs_get_str(handle, NVS_PANEL_ID_KEY, stored, &len) != ESP_OK) {
            stored[0] = '\0';
        }
        nvs_close(handle);
    }

    // The panel picked in the web flasher wins: it was chosen for this flash.
    // Its image is erased only once the choice is stored, so a boot cut short
    // (or a failed write) takes it again rather than losing it.
    char hint[PANEL_ID_MAX_LEN];
    if (panel_hint_read(hint, sizeof(hint))) {
        if (!epaper_panel_find(panels, count, hint)) {
            ESP_LOGW(TAG, "The web flasher's panel '%s' isn't one of this board's", hint);
            panel_hint_clear();
        } else if (strcmp(hint, stored) == 0) {
            panel_hint_clear();
        } else {
            if (write_id(hint) == ESP_OK) {
                forget_image_etag();
                panel_hint_clear();
            }
            snprintf(stored, sizeof(stored), "%s", hint);
        }
    }

    bool legacy_mirror = read_legacy_mirror();
    const epaper_panel_t *panel = epaper_panel_choose(panels, count, stored, legacy_mirror);
    if (legacy_mirror && stored[0]) {
        // Migrated on an earlier boot whose clean-up didn't stick
        erase_legacy_mirror();
    } else if (legacy_mirror) {
        // Once: the mirror setting becomes the panel it was for, or goes
        if (!panel->mirror) {
            ESP_LOGW(TAG, "The mirror setting was on, but no panel of this board needs it");
            erase_legacy_mirror();
        } else if (write_id(panel->id) == ESP_OK) {
            ESP_LOGI(TAG, "The mirror setting was on: driving the %s", panel->label);
            erase_legacy_mirror();
        } else {
            // Kept, so the next boot tries again rather than forgetting the panel
            ESP_LOGW(TAG, "Couldn't store the %s; keeping the mirror setting", panel->label);
        }
    }
    if (stored[0] && strcmp(stored, panel->id) != 0) {
        ESP_LOGW(TAG, "Stored panel '%s' isn't one of this board's", stored);
    }

    ESP_LOGI(TAG, "Panel: %s (%s, %s)", panel->label, panel->id, panel->display_type);
    epaper_select(panel);
}

esp_err_t panel_store_save(const char *id)
{
    size_t count = 0;
    const epaper_panel_t *const *panels = board_hal_get_panels(&count);
    const epaper_panel_t *panel = epaper_panel_find(panels, count, id);
    if (!panel) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = write_id(panel->id);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Panel from the next boot: %s", panel->label);
        const epaper_panel_t *current = epaper_get_panel();
        if (current != panel) {
            // The image server's "not modified" would leave another panel
            // blank, or keep a picture drawn the wrong way round
            forget_image_etag();
        }
    }
    return err;
}

esp_err_t panel_store_keep_after_erase(void)
{
    const epaper_panel_t *panel = epaper_get_panel();
    if (!panel) {
        return ESP_ERR_INVALID_STATE;
    }
    // nvs_flash_erase() leaves the partition uninitialized
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        err = write_id(panel->id);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Couldn't keep the panel through the reset: %s", esp_err_to_name(err));
    }
    return err;
}

void panel_store_add_json(cJSON *obj)
{
    const epaper_panel_t *current = epaper_get_panel();
    cJSON_AddStringToObject(obj, "panel", current ? current->id : "");

    size_t count = 0;
    const epaper_panel_t *const *panels = board_hal_get_panels(&count);
    cJSON *list = cJSON_AddArrayToObject(obj, "panels");
    for (size_t i = 0; list && i < count; i++) {
        cJSON *item = cJSON_CreateObject();
        if (!item) {
            break;
        }
        cJSON_AddStringToObject(item, "id", panels[i]->id);
        cJSON_AddStringToObject(item, "label", panels[i]->label);
        cJSON_AddStringToObject(item, "display_type", panels[i]->display_type);
        if (panels[i]->connector) {
            cJSON_AddStringToObject(item, "connector", panels[i]->connector);
        } else {
            cJSON_AddNullToObject(item, "connector");
        }
        cJSON_AddItemToArray(list, item);
    }
}
