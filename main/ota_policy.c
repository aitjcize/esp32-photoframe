#include "ota_policy.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "esp_log.h"
#include "version.h"

static const char *TAG = "ota_manager";

bool ota_release_parse(const char *json_text, const char *board_name, char *latest_version,
                       size_t version_len, char *download_url, size_t url_len)
{
    // Parse JSON response
    cJSON *json = cJSON_Parse(json_text);
    if (json == NULL) {
        ESP_LOGE(TAG, "Failed to parse JSON response");
        return false;
    }

    // Get tag_name (version)
    cJSON *tag_name = cJSON_GetObjectItem(json, "tag_name");
    if (tag_name == NULL || !cJSON_IsString(tag_name)) {
        ESP_LOGE(TAG, "tag_name not found in response");
        cJSON_Delete(json);
        return false;
    }

    snprintf(latest_version, version_len, "%s", tag_name->valuestring);

    // Get assets array and find .bin file
    cJSON *assets = cJSON_GetObjectItem(json, "assets");
    if (assets == NULL || !cJSON_IsArray(assets)) {
        ESP_LOGE(TAG, "assets not found in response");
        cJSON_Delete(json);
        return false;
    }

    bool found_binary = false;
    cJSON *asset = NULL;

    char target_binary[64];
    snprintf(target_binary, sizeof(target_binary), "esp32-photoframe-%s.bin", board_name);
    ESP_LOGI(TAG, "Searching for board-specific OTA binary: %s", target_binary);

    cJSON_ArrayForEach(asset, assets)
    {
        cJSON *name = cJSON_GetObjectItem(asset, "name");
        if (name && cJSON_IsString(name)) {
            const char *asset_name = name->valuestring;
            // Look for board-specific binary
            if (strcmp(asset_name, target_binary) == 0) {
                cJSON *browser_download_url = cJSON_GetObjectItem(asset, "browser_download_url");
                // Only an https:// address that fits the buffer is followed: a download over
                // plain http would carry the firmware without TLS, and a cut-off address would
                // download nothing sensible.
                if (browser_download_url && cJSON_IsString(browser_download_url) &&
                    strncmp(browser_download_url->valuestring, "https://", 8) == 0 &&
                    strlen(browser_download_url->valuestring) < url_len) {
                    snprintf(download_url, url_len, "%s", browser_download_url->valuestring);
                    found_binary = true;
                    ESP_LOGI(TAG, "Found firmware binary: %s", asset_name);
                    break;
                }
            }
        }
    }

    cJSON_Delete(json);

    if (!found_binary) {
        ESP_LOGE(TAG, "No .bin file found in release assets");
        return false;
    }
    return true;
}

bool ota_should_auto_install(bool automatic_check, const char *current, int cmp,
                             bool auto_update_enabled, const char *latest_version,
                             const char *rolled_back_version)
{
    // Automatic updates install what the daily (or boot) check finds, never
    // what a user's "Check" finds -- that one offers Install instead.
    bool auto_install = automatic_check && cmp < 0 && auto_update_enabled;
    if (auto_install && version_is_dev(current)) {
        // Every release counts as newer than a dev build, so this would
        // replace a test build at its first boot
        ESP_LOGI(TAG, "Not installing %s automatically over development build %s", latest_version,
                 current);
        auto_install = false;
    }
    if (auto_install && rolled_back_version[0] &&
        version_compare(latest_version, rolled_back_version) == 0) {
        ESP_LOGW(TAG, "Not installing %s automatically: this frame rolled back from it",
                 latest_version);
        auto_install = false;
    }
    return auto_install;
}

bool ota_battery_voltage_allows_auto_update(int mv)
{
    if (mv >= 0 && mv < OTA_AUTO_MIN_BATTERY_MV) {
        ESP_LOGW(TAG, "Battery at %d mV, below %d mV: not updating automatically", mv,
                 OTA_AUTO_MIN_BATTERY_MV);
        return false;
    }
    return true;
}

bool ota_rolled_back_is_stale(const char *current_version, const char *rolled_back_version)
{
    return version_compare(current_version, rolled_back_version) >= 0;
}

ota_trial_action_t ota_trial_decide(const char *running_label, const char *current,
                                    const char *from, const char *from_version, const char *version,
                                    bool (*has_invalid_partition)(void), bool reset_was_crash,
                                    uint8_t *crashes)
{
    // Back where the update started. The software rollback records itself
    // and ends the trial before restarting, so this is the bootloader's
    // rollback -- which marks the partition on trial invalid -- or the same
    // firmware flashed by hand, which leaves no invalid partition.
    if (strcmp(running_label, from) == 0 && strcmp(current, from_version) == 0 &&
        has_invalid_partition()) {
        return OTA_TRIAL_ROLLED_BACK;
    }
    if (strcmp(running_label, from) == 0 || version_compare(current, version) != 0) {
        // Not the firmware on trial, and not rolled back from it: flashed by
        // hand since, which ends the trial
        return OTA_TRIAL_DROP;
    }

    if (reset_was_crash && *crashes < UINT8_MAX) {
        (*crashes)++;
    }
    return *crashes < OTA_TRIAL_MAX_CRASHES ? OTA_TRIAL_CONTINUE : OTA_TRIAL_ROLL_BACK;
}

// Waits, a second at a time out of *timeout_s, for the running check to end;
// false if it is still running when the time is up
static bool wait_for_check(const ota_check_ops_t *ops, int *timeout_s)
{
    while (*timeout_s > 0 && ops->checking(ops->ctx)) {
        ops->wait_1s(ops->ctx);
        (*timeout_s)--;
    }
    return !ops->checking(ops->ctx);
}

ota_check_result_t ota_check_and_wait(const ota_check_ops_t *ops, int timeout_s)
{
    // A second check can't start alongside a running one, and a request
    // arriving just after the frame woke would otherwise fail outright
    if (ops->checking(ops->ctx)) {
        if (!wait_for_check(ops, &timeout_s)) {
            return OTA_CHECK_TIMED_OUT;
        }
        if (!ops->failed(ops->ctx)) {
            return OTA_CHECK_DONE;
        }
    }

    if (!ops->start(ops->ctx)) {
        return OTA_CHECK_NOT_STARTED;
    }
    return wait_for_check(ops, &timeout_s) ? OTA_CHECK_DONE : OTA_CHECK_TIMED_OUT;
}
