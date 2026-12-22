#include "ota_trial.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"
#include "ota_policy.h"
#include "version.h"

static const char *TAG = "ota_trial";

#define OTA_NVS_NAMESPACE "ota"
#define TRIAL_FROM_KEY "trial_from"
#define TRIAL_FROM_VER_KEY "trial_from_ver"
#define TRIAL_VER_KEY "trial_ver"
#define TRIAL_CRASHES_KEY "trial_crashes"
// Set by the trial firmware's first boot: back where the update started, the
// frame went back from it even if the bootloader's record of that was lost
#define TRIAL_RAN_KEY "trial_ran"
// A release tag served on both channels is still the same failed image.
static const char *const rollback_keys[] = {"rolled_back", "dev_rollback"};

static bool s_pending = false;
static char s_rolled_back[2][32];

bool ota_trial_pending(void)
{
    return s_pending;
}

bool ota_trial_awaits_health(const char *current_version)
{
    const char *failed = ota_trial_rolled_back(version_is_dev(current_version));
    return s_pending || (failed[0] && strcmp(current_version, failed) == 0);
}

const char *ota_trial_rolled_back(bool dev_build)
{
    return s_rolled_back[dev_build];
}

bool ota_trial_should_auto_install(bool automatic, const char *current, bool dev_channel,
                                   bool enabled, const char *latest)
{
    return ota_should_auto_install(automatic, current, dev_channel, enabled, latest,
                                   ota_trial_rolled_back(version_is_dev(latest)));
}

static void end_trial(nvs_handle_t h)
{
    nvs_erase_key(h, TRIAL_FROM_KEY);
    nvs_erase_key(h, TRIAL_FROM_VER_KEY);
    nvs_erase_key(h, TRIAL_VER_KEY);
    nvs_erase_key(h, TRIAL_CRASHES_KEY);
    nvs_erase_key(h, TRIAL_RAN_KEY);
}

static esp_err_t record_rolled_back(nvs_handle_t h, const char *version)
{
    bool dev = version_is_dev(version);
    snprintf(s_rolled_back[dev], sizeof(s_rolled_back[dev]), "%s", version);
    return nvs_set_str(h, rollback_keys[dev], version);
}

// Each crash on trial counts (deep-sleep wakes and restarts don't); the last one
// goes back to the previous partition. The rolled-back version is remembered so
// automatic updates skip it.
void ota_trial_boot(const ota_trial_boot_t *b)
{
    s_pending = false;
    nvs_handle_t h;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        size_t len = sizeof(s_rolled_back[i]);
        if (nvs_get_str(h, rollback_keys[i], s_rolled_back[i], &len) != ESP_OK) {
            s_rolled_back[i][0] = '\0';
        }
    }
    // Older firmware could record a manually uploaded Dev image in the only slot.
    if (version_is_dev(s_rolled_back[0])) {
        if (!strcmp(s_rolled_back[1], s_rolled_back[0]) ||
            (record_rolled_back(h, s_rolled_back[0]) == ESP_OK && nvs_commit(h) == ESP_OK)) {
            nvs_erase_key(h, rollback_keys[0]);
            nvs_commit(h);
        }
        s_rolled_back[0][0] = '\0';
    }
    if (s_rolled_back[0][0] && ota_rolled_back_is_stale(b->current_version, s_rolled_back[0])) {
        nvs_erase_key(h, rollback_keys[0]);
        nvs_commit(h);
        s_rolled_back[0][0] = '\0';
    }

    char from[17] = {0};
    char from_version[32] = {0};
    char version[32] = {0};
    size_t len = sizeof(from);
    if (nvs_get_str(h, TRIAL_FROM_KEY, from, &len) != ESP_OK) {
        nvs_close(h);
        return;
    }
    len = sizeof(from_version);
    nvs_get_str(h, TRIAL_FROM_VER_KEY, from_version, &len);
    len = sizeof(version);
    nvs_get_str(h, TRIAL_VER_KEY, version, &len);
    uint8_t crashes = 0;
    nvs_get_u8(h, TRIAL_CRASHES_KEY, &crashes);
    uint8_t ran = 0;
    nvs_get_u8(h, TRIAL_RAN_KEY, &ran);

    if (strcmp(b->running_label, from) == 0) {
        // Back on the firmware the update started from, which proved itself:
        // confirmed first, or a reset before ota_manager_init would have a
        // rollback bootloader revert it
        b->confirm_running();
    }

    switch (ota_trial_decide(b->running_label, b->current_version, from, from_version, version,
                             b->has_invalid_partition, ran != 0, b->reset_was_crash, &crashes)) {
    case OTA_TRIAL_ROLLED_BACK:
        ESP_LOGW(TAG, "Firmware %s was rolled back; not installing it automatically", version);
        if (version[0]) {
            record_rolled_back(h, version);
        }
        end_trial(h);
        nvs_commit(h);
        nvs_close(h);
        return;
    case OTA_TRIAL_DROP:
        ESP_LOGI(TAG, "Dropping the trial of %s: running %s", version, b->current_version);
        end_trial(h);
        nvs_commit(h);
        nvs_close(h);
        return;
    case OTA_TRIAL_CONTINUE:
        ESP_LOGI(TAG, "Firmware %s on trial: %u of %d crashes", b->current_version, crashes,
                 OTA_TRIAL_MAX_CRASHES);
        nvs_set_u8(h, TRIAL_CRASHES_KEY, crashes);
        nvs_set_u8(h, TRIAL_RAN_KEY, 1);
        nvs_commit(h);
        nvs_close(h);
        s_pending = true;
        return;
    case OTA_TRIAL_ROLL_BACK:
        break;
    }

    // Remembered before the switch, which a power loss could otherwise beat. The
    // trial stays until the previous firmware boots and drops it, so a reset that
    // reverts the switch finds it again.
    bool dev = version_is_dev(version);
    char previous[sizeof(s_rolled_back[dev])];
    memcpy(previous, s_rolled_back[dev], sizeof(previous));
    record_rolled_back(h, version);
    nvs_commit(h);
    if (!b->set_boot(from)) {
        ESP_LOGE(TAG, "Firmware %s keeps crashing, but %s can't be booted; keeping it",
                 b->current_version, from);
        // The version remembered before stays excluded
        if (previous[0]) {
            record_rolled_back(h, previous);
        } else {
            nvs_erase_key(h, rollback_keys[dev]);
            s_rolled_back[dev][0] = '\0';
        }
        end_trial(h);
        nvs_commit(h);
        nvs_close(h);
        return;
    }
    nvs_close(h);
    ESP_LOGE(TAG, "Firmware %s crashed %d times; rolling back to %s", b->current_version,
             OTA_TRIAL_MAX_CRASHES, from);
    b->restart();
}

esp_err_t ota_trial_start(const char *from_label, const char *from_version, const char *version)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    s_pending = false;
    // Cleared before the rest, so no other trial's mark is read as this one's
    nvs_erase_key(h, TRIAL_RAN_KEY);
    err = nvs_set_str(h, TRIAL_FROM_KEY, from_label);
    if (err == ESP_OK) {
        err = nvs_set_str(h, TRIAL_FROM_VER_KEY, from_version);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, TRIAL_VER_KEY, version);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, TRIAL_CRASHES_KEY, 0);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    if (err != ESP_OK) {
        end_trial(h);
        nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void ota_trial_cancel(void)
{
    nvs_handle_t h;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        end_trial(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

bool ota_trial_mark_healthy(const char *current_version)
{
    bool dev = version_is_dev(current_version);
    if (s_rolled_back[dev][0] && strcmp(current_version, s_rolled_back[dev]) == 0) {
        // Installed again by hand, and it works
        nvs_handle_t h;
        if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
            nvs_erase_key(h, rollback_keys[dev]);
            nvs_commit(h);
            nvs_close(h);
            s_rolled_back[dev][0] = '\0';
        }
    }
    if (!s_pending) {
        return false;
    }
    s_pending = false;
    ota_trial_cancel();
    return true;
}
