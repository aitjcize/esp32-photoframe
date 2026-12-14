#include "wifi_store.h"

#include "config.h"
#include "config_manager.h"
#include "nvs.h"

static void set_flag(const char *key, bool on)
{
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return;
    }
    if (on) {
        nvs_set_u8(nvs_handle, key, 1);
    } else {
        nvs_erase_key(nvs_handle, key);
    }
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
}

void wifi_store_forget(void)
{
    // The skip first, so no step imports wifi.txt; the mode last, so a hotspot
    // frame stays one until its network is gone
    set_flag(NVS_WIFI_SKIP_SD_KEY, true);
    // Setup draws a new password, shutting out phones that knew the old one
    config_manager_set_setup_password("");
    config_manager_set_wifi_credentials("", "");
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);
}

bool wifi_store_sd_import_allowed(void)
{
    nvs_handle_t nvs_handle;
    uint8_t skip = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle) == ESP_OK) {
        nvs_get_u8(nvs_handle, NVS_WIFI_SKIP_SD_KEY, &skip);
        nvs_close(nvs_handle);
    }
    return skip == 0;
}

void wifi_store_setup_done(void)
{
    set_flag(NVS_SETUP_COMPLETE_KEY, true);
    set_flag(NVS_WIFI_SKIP_SD_KEY, false);
    config_manager_set_setup_password("");
}

bool wifi_store_switch_mode(wifi_op_mode_t mode, const char *hotspot_password,
                            bool (*reply)(void *ctx), void *ctx)
{
    if (mode == WIFI_OP_MODE_HOTSPOT) {
        config_manager_set_hotspot_password(hotspot_password);
        config_manager_set_hotspot_qr_pending(true);
    }
    if (!reply(ctx)) {
        return false;
    }
    config_manager_set_wifi_op_mode(mode);
    if (mode == WIFI_OP_MODE_STA) {
        // Show where to find the frame once on the network, as after setup
        set_flag(NVS_SETUP_COMPLETE_KEY, true);
    }
    return true;
}
