#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "config.h"

// The frame's WiFi operating mode (#90). STA joins the owner's network.
// HOTSPOT never joins one: a wake-key wake serves the full web UI over the
// frame's own WPA2 hotspot, and scheduled wakes rotate from local storage
// with the radio off.
//
// Kept free of ESP-IDF headers so it is host-tested.
typedef enum { WIFI_OP_MODE_STA = 0, WIFI_OP_MODE_HOTSPOT = 1 } wifi_op_mode_t;

// Length of the setup and standalone hotspots' passwords, and the characters
// they are drawn from: no 0/o, 1/l/i, should anyone type one in
#define SETUP_AP_PASSWORD_LEN 12
#define SETUP_AP_PASSWORD_ALPHABET "23456789abcdefghjkmnpqrstuvwxyz"

// "sta" or "hotspot", as the API and the setup page name them
const char *wifi_mode_name(wifi_op_mode_t mode);

// The mode a name stands for; false for anything else
bool wifi_mode_parse(const char *name, wifi_op_mode_t *out);

// The rotation a mode can run: a hotspot has no network to fetch from, so
// URL rotation becomes storage rotation. The stored setting is kept for when
// the frame goes back to STA.
rotation_mode_t wifi_mode_rotation(rotation_mode_t stored, wifi_op_mode_t mode);

// What a scheduled or ROTATE wake may need the network for
typedef struct {
    bool url_rotation;    // the picture itself
    bool home_assistant;  // may veto the rotation, and gets the battery level
    bool status_report;   // the status update URL is set
    bool update_check;    // automatic updates are on and the daily check is due
    bool clock_sync;      // wake_policy_clock_sync_due()
} wifi_wake_needs_t;

typedef enum {
    WIFI_WAKE_OFF,
    WIFI_WAKE_URL_ROTATION,
    WIFI_WAKE_HOME_ASSISTANT,
    WIFI_WAKE_STATUS_REPORT,
    WIFI_WAKE_UPDATE_CHECK,
    WIFI_WAKE_CLOCK_SYNC,
} wifi_wake_reason_t;

// Why such a wake joins WiFi: the first of its needs, so WIFI_WAKE_CLOCK_SYNC
// means the clock alone. WIFI_WAKE_OFF without any, and always for a frame that
// has no network to join (its own hotspot, or never set up).
wifi_wake_reason_t wifi_mode_wake_reason(wifi_op_mode_t mode, bool provisioned,
                                         wifi_wake_needs_t needs);
const char *wifi_mode_wake_reason_name(wifi_wake_reason_t reason);

// Whether such a wake shows the "Wi-Fi password rejected" screen: once, and only
// if the picture needs the network. A rotation from storage draws over it.
bool wifi_mode_wake_shows_rejected(wifi_wake_reason_t reason, bool rejected, bool shown);

// Shows a hotspot password as a join QR with show(): a new one, which no
// phone knows, or a pending one (drawn when switching from the web UI or
// app, which showed it) unless that would lose the picture on the panel
// (one that can't come back from storage that outlives a restart). Returns
// whether it stays pending: until the session's sleep puts the picture back,
// so a restart in between shows it again.
bool wifi_mode_show_hotspot_qr(bool new_password, bool pending, bool would_lose_picture,
                               void (*show)(void));

// Whether drawing over the panel loses its picture: only without storage that
// outlives a restart. With it, the session's sleep puts the last picture back,
// or the next one if that file is gone; the panel's record may also be stale
// (setup screens drawn since), so it can't tell.
bool wifi_mode_would_lose_picture(bool persistent_storage);

// The hotspot's setup-complete screen goes up on the first start after setup
// chose the hotspot, unless the join QR took the panel
bool wifi_mode_show_hotspot_setup_complete(bool after_setup, bool qr_shown);

// Where a scanned network goes in a list of `count` (at most `max`) others: its
// own SSID's entry if it is stronger, a free one (== count), or in a full list
// the weakest's. -1 to drop it.
typedef struct {
    uint8_t ssid[33];
    int8_t rssi;
} wifi_scan_entry_t;
int wifi_mode_scan_slot(const wifi_scan_entry_t *list, int count, int max, const uint8_t *ssid,
                        int8_t rssi);

// Whether the frame is on a network for time sync and update checks
bool wifi_mode_has_network(wifi_op_mode_t mode);

// Whether Home Assistant at ha_url can be reached: never from the hotspot,
// which has no network; the URL is kept for when the frame is back on one
bool wifi_mode_ha_usable(wifi_op_mode_t mode, const char *ha_url);

// The password to join ssid with when leaving the hotspot: the typed one, or
// with none typed, the saved one if ssid is the saved network
const char *wifi_mode_sta_password(const char *ssid, const char *typed, const char *saved_ssid,
                                   const char *saved_password);

// Whether the browser may set the clock to `timestamp`: only a hotspot frame,
// which has no time server, and only to a time after 2024
bool wifi_mode_clock_settable(wifi_op_mode_t mode, time_t timestamp);

// Fill out[0..len-1] with characters of SETUP_AP_PASSWORD_ALPHABET drawn with
// next_random, every character equally likely, and NUL-terminate it (out holds
// len + 1). next_random must be a true RNG (esp_random() with the radio on).
void wifi_mode_make_password(char *out, size_t len, uint32_t (*next_random)(void));
