#include "ota_store.h"

#include <stdint.h>

#include "nvs.h"
#include "ota_policy.h"

#define NS "ota"
#define CHANNEL_KEY "dev_channel"
// Keep Dev offers out of the keys read by older, Stable-only firmware.
#define LATEST(dev) ((dev) ? "dev_latest" : "latest_ver")
#define STATE(dev) ((dev) ? "dev_state" : "state")

void ota_store_load(ota_status_t *status)
{
    status->dev_channel = false;
    status->latest_version[0] = '\0';
    status->state = OTA_STATE_IDLE;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t channel = 0, state = 0;
    bool dev = nvs_get_u8(h, CHANNEL_KEY, &channel) == ESP_OK && channel == 1;
    status->dev_channel = dev;
    size_t len = sizeof(status->latest_version);
    if (nvs_get_str(h, LATEST(dev), status->latest_version, &len) != ESP_OK) {
        status->latest_version[0] = '\0';
    } else if (nvs_get_u8(h, STATE(dev), &state) == ESP_OK && state == OTA_STATE_UPDATE_AVAILABLE &&
               ota_update_available(dev, status->current_version, status->latest_version)) {
        status->state = OTA_STATE_UPDATE_AVAILABLE;
    }
    nvs_close(h);
}

esp_err_t ota_store_save_offer(const ota_status_t *status)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, LATEST(status->dev_channel), status->latest_version);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, STATE(status->dev_channel), status->state);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t ota_store_switch(bool dev)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    // Clear the destination first. Even a reset between writes cannot
    // resurrect an old offer or mix channels.
    err = nvs_set_str(h, LATEST(dev), "");
    if (err == ESP_OK) {
        err = nvs_set_u8(h, CHANNEL_KEY, dev);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
