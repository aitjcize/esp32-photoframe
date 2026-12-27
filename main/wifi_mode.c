#include "wifi_mode.h"

#include <string.h>

const char *wifi_mode_name(wifi_op_mode_t mode)
{
    return mode == WIFI_OP_MODE_HOTSPOT ? "hotspot" : "sta";
}

bool wifi_mode_parse(const char *name, wifi_op_mode_t *out)
{
    if (name == NULL) {
        return false;
    }
    if (strcmp(name, "sta") == 0) {
        *out = WIFI_OP_MODE_STA;
        return true;
    }
    if (strcmp(name, "hotspot") == 0) {
        *out = WIFI_OP_MODE_HOTSPOT;
        return true;
    }
    return false;
}

rotation_mode_t wifi_mode_rotation(rotation_mode_t stored, wifi_op_mode_t mode)
{
    return mode == WIFI_OP_MODE_HOTSPOT ? ROTATION_MODE_STORAGE : stored;
}

wifi_wake_reason_t wifi_mode_wake_reason(wifi_op_mode_t mode, bool provisioned,
                                         wifi_wake_needs_t needs)
{
    if (!wifi_mode_has_network(mode) || !provisioned) {
        return WIFI_WAKE_OFF;
    }
    return needs.url_rotation     ? WIFI_WAKE_URL_ROTATION
           : needs.home_assistant ? WIFI_WAKE_HOME_ASSISTANT
           : needs.status_report  ? WIFI_WAKE_STATUS_REPORT
           : needs.update_check   ? WIFI_WAKE_UPDATE_CHECK
           : needs.clock_sync     ? WIFI_WAKE_CLOCK_SYNC
                                  : WIFI_WAKE_OFF;
}

const char *wifi_mode_wake_reason_name(wifi_wake_reason_t reason)
{
    static const char *const names[] = {
        [WIFI_WAKE_OFF] = "nothing",
        [WIFI_WAKE_URL_ROTATION] = "URL rotation",
        [WIFI_WAKE_HOME_ASSISTANT] = "Home Assistant",
        [WIFI_WAKE_STATUS_REPORT] = "the status report",
        [WIFI_WAKE_UPDATE_CHECK] = "the firmware update check",
        [WIFI_WAKE_CLOCK_SYNC] = "the clock",
    };
    return names[reason];
}

bool wifi_mode_wake_shows_rejected(wifi_wake_reason_t reason, bool rejected, bool shown)
{
    return rejected && !shown && reason == WIFI_WAKE_URL_ROTATION;
}

bool wifi_mode_show_hotspot_qr(bool new_password, bool pending, bool would_lose_picture,
                               void (*show)(void))
{
    if (!new_password && !(pending && !would_lose_picture)) {
        return false;
    }
    show();
    return true;
}

bool wifi_mode_would_lose_picture(bool persistent_storage)
{
    return !persistent_storage;
}

bool wifi_mode_show_hotspot_setup_complete(bool after_setup, bool qr_shown)
{
    return after_setup && !qr_shown;
}

bool wifi_mode_has_network(wifi_op_mode_t mode)
{
    return mode == WIFI_OP_MODE_STA;
}

bool wifi_mode_ha_usable(wifi_op_mode_t mode, const char *ha_url)
{
    return mode == WIFI_OP_MODE_STA && ha_url && ha_url[0];
}

const char *wifi_mode_sta_password(const char *ssid, const char *typed, const char *saved_ssid,
                                   const char *saved_password)
{
    if (typed && typed[0]) {
        return typed;
    }
    if (saved_ssid && saved_password && strcmp(ssid, saved_ssid) == 0) {
        return saved_password;
    }
    return "";
}

// 2024-01-01T00:00:00Z: no real clock reads earlier, so a time before it is a
// browser with a reset clock
#define CLOCK_MIN_TIMESTAMP 1704067200

bool wifi_mode_clock_settable(wifi_op_mode_t mode, time_t timestamp)
{
    return mode == WIFI_OP_MODE_HOTSPOT && timestamp >= CLOCK_MIN_TIMESTAMP;
}

void wifi_mode_make_password(char *out, size_t len, uint32_t (*next_random)(void))
{
    static const char alphabet[] = SETUP_AP_PASSWORD_ALPHABET;
    const uint32_t n = sizeof(alphabet) - 1;
    for (size_t i = 0; i < len; i++) {
        // Reject the top of the range so every character is equally likely
        uint32_t r;
        do {
            r = next_random();
        } while (r >= UINT32_MAX - UINT32_MAX % n);
        out[i] = alphabet[r % n];
    }
    out[len] = '\0';
}

int wifi_mode_scan_slot(const wifi_scan_entry_t *list, int count, int max, const uint8_t *ssid,
                        int8_t rssi)
{
    int weakest = 0;
    for (int i = 0; i < count; i++) {
        if (strcmp((const char *) list[i].ssid, (const char *) ssid) == 0) {
            return rssi > list[i].rssi ? i : -1;
        }
        if (list[i].rssi < list[weakest].rssi) {
            weakest = i;
        }
    }
    if (count < max) {
        return count;
    }
    return count > 0 && rssi > list[weakest].rssi ? weakest : -1;
}
