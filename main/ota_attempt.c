#include "ota_attempt.h"

#include <stdatomic.h>
#include <stdint.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"
#include "ota_policy.h"
#include "periodic_tasks.h"

static const char *TAG = "ota_attempt";

#define TRIES_KEY "auto_tries"  // tries since the last one concluded
#define ERROR_KEY "auto_error"  // why the last one didn't end well

// Closed only once NVS has the outcome, so a reader never sees the placeholder
static atomic_bool s_open;

static uint8_t load_tries(void)
{
    uint8_t tries = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_OTA_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, TRIES_KEY, &tries);
        nvs_close(h);
    }
    return tries;
}

// tries < 0 leaves the count alone
static void save(int tries, const char *error)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_OTA_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (tries >= 0) {
            err = nvs_set_u8(h, TRIES_KEY, (uint8_t) tries);
        }
        if (err == ESP_OK) {
            err = nvs_set_str(h, ERROR_KEY, error);
        }
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save the update try: %s", esp_err_to_name(err));
    }
}

void ota_attempt_begin(void)
{
    s_open = true;
    int tries = load_tries();
    if (tries < UINT8_MAX) {
        tries++;
    }
    save(tries, "The last automatic update was interrupted");
    // Last: power lost before this leaves the check as due as it was
    periodic_tasks_run_in(OTA_CHECK_TASK_NAME, ota_retry_delay_sec(tries));
}

void ota_attempt_conclude(void)
{
    save(0, "");
    s_open = false;
    periodic_tasks_update_last_run(OTA_CHECK_TASK_NAME);
}

void ota_attempt_put_off(const char *reason)
{
    ESP_LOGW(TAG, "No automatic update today: %s", reason);
    save(0, reason);
    s_open = false;
    periodic_tasks_update_last_run(OTA_CHECK_TASK_NAME);
}

void ota_attempt_failed(const char *reason)
{
    if (!s_open) {
        return;
    }
    ESP_LOGW(TAG, "Automatic update failed (try %u): %s", load_tries(), reason);
    save(-1, reason);
    s_open = false;
}

void ota_attempt_reset(void)
{
    save(0, "");
    s_open = false;
}

bool ota_attempt_last_error(char *buf, size_t len)
{
    buf[0] = '\0';
    nvs_handle_t h;
    if (s_open || nvs_open(NVS_OTA_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    if (nvs_get_str(h, ERROR_KEY, buf, &len) != ESP_OK) {
        buf[0] = '\0';
    }
    nvs_close(h);
    return buf[0] != '\0';
}
