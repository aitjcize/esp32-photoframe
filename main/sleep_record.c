#include "sleep_record.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "sleep_record";

#define NVS_SLEEP_NAMESPACE "sleep"
#define NVS_SLEEP_RECORD_KEY "record"

#define ALARM_MIN_SEC 15

void sleep_record_save(const sleep_record_t *record)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_SLEEP_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, NVS_SLEEP_RECORD_KEY, record, sizeof(*record));
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save: %s", esp_err_to_name(err));
    }
}

bool sleep_record_load(sleep_record_t *record)
{
    memset(record, 0, sizeof(*record));
    nvs_handle_t h;
    if (nvs_open(NVS_SLEEP_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    sleep_record_t stored;
    size_t len = sizeof(stored);
    bool ok =
        nvs_get_blob(h, NVS_SLEEP_RECORD_KEY, &stored, &len) == ESP_OK && len == sizeof(stored);
    nvs_close(h);
    if (ok) {
        *record = stored;
    }
    return ok;
}

uint32_t sleep_record_alarm_delay(time_t target, time_t now)
{
    return target > now + ALARM_MIN_SEC ? (uint32_t) (target - now) : ALARM_MIN_SEC;
}

time_t sleep_record_clock(const sleep_record_t *record, board_hal_wake_t wake, uint32_t alarm_left,
                          uint32_t uptime)
{
    if (record->alarm_at <= 0) {
        return 0;
    }
    if (alarm_left > 0) {
        // Longer than the record allows: the alarm is someone else's
        return alarm_left < record->alarm_at ? record->alarm_at - alarm_left + uptime : 0;
    }
    return wake == BOARD_HAL_WAKE_TIMER ? record->alarm_at + uptime : 0;
}
