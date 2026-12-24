#ifndef UTILS_H
#define UTILS_H

#include <stdbool.h>
#include <time.h>

#include "cJSON.h"
#include "esp_err.h"
#include "rotation_source.h"
#include "wifi_mode.h"

// Apply config values from a parsed cJSON object.
// Handles all config fields including side effects (WiFi, mDNS, timers, etc.).
// Fields not present in the JSON are left unchanged.
// Returns ESP_FAIL if WiFi connection fails (other fields still applied up to that point).
// Touches the config on success unless from_remote, under the write lock.
// Does NOT take ownership of root - caller must free with cJSON_Delete().
// from_remote marks config pushed by the image server rather than sent by a
// client of the device's own API; such config may not touch the device
// password.
// Validates, stores and activates a POSIX TZ rule; on failure `msg` says why
esp_err_t config_apply_timezone(const char *tz, char *msg, size_t msg_len);

esp_err_t apply_config_from_json(cJSON *root, bool from_remote);
// The caller holds the write lock and is responsible for touching the config.
esp_err_t apply_config_from_json_locked(cJSON *root, bool from_remote);

typedef enum {
    MANAGER_APPLIED,
    MANAGER_NOT_ALLOWED,  // url's server may not manage the frame
    MANAGER_SUPERSEDED,   // the frame's config changed since `asked`
} manager_apply_t;

// Runs apply(arg) with config writes locked, if `url`'s server may manage the
// frame then and the config wasn't touched since `asked`
// (config_manager_get_config_edits when its request went): checked under the
// lock, so a revocation or an edit that finished first holds. apply returns
// whether it changed anything; the config is touched then.
manager_apply_t config_apply_as_manager(const char *url, uint32_t asked, bool (*apply)(void *),
                                        void *arg);

// Get/set the last image fetch error (transient, for UI display)
void utils_set_last_fetch_error(const char *error);
const char *utils_get_last_fetch_error(void);

// Seconds the server asked us to stay awake after the last image fetch (via the
// X-Post-Rotate-Wait-Sec response header) so it can pull our config. 0 if none.
int utils_get_post_rotate_wait_sec(void);

// Last cert pin error (transient). set: stash a message after a failed pin.
// consume: read and clear; returns "" if empty. Used by the config HTTP handler
// to surface why apply_config_from_json returned ESP_FAIL.
void utils_set_cert_pin_error(const char *msg);
const char *utils_consume_cert_pin_error(void);

// Last config-validation error (transient). set: stash a message when a config
// value is rejected (e.g. an invalid cron expression). consume: read and clear.
void utils_set_config_error(const char *msg);
const char *utils_consume_config_error(void);

// What asked for an image rotation. Only the ROTATE button ever starts one:
// BOOT wakes the web UI and CLEAR blanks the panel, neither fetches.
typedef enum {
    ROTATION_TRIGGER_SCHEDULE,       // Cron schedule (deep-sleep timer wake or awake rotation)
    ROTATION_TRIGGER_ROTATE_BUTTON,  // ROTATE button (deep-sleep wake or press while awake)
    ROTATION_TRIGGER_API,            // POST /api/rotate (web UI, Home Assistant, scripts)
} rotation_trigger_t;

// Header value for a trigger: "schedule", "rotate_button" or "api"
const char *rotation_trigger_name(rotation_trigger_t trigger);

// Fetch an image from a schedule's URL, with its token, header and album
// setting, process it, and show it on the display. PNG and
// JPEG sources stream straight to the panel; EPDGZ and BMP sources are saved
// to a file (moved into the Downloads album when enabled) and displayed from
// there. Returns ESP_OK on success (including 304), error code on failure.
// On HTTP 304 Not Modified, *not_modified (if non-NULL) is set to true and
// the eInk keeps the image it already holds. not_modified may be NULL if the
// caller doesn't care. The schedule's id is sent as X-Rotation-Schedule.
esp_err_t fetch_and_display_image_from_url(const schedule_t *sched, rotation_trigger_t trigger,
                                           bool *not_modified);

// Trigger image rotation based on configured rotation mode
// Handles both URL and SD card rotation modes. `trigger` says what asked for
// it; URL mode tells the server in the X-Rotation-Trigger request header.
// Returns ESP_OK on success, error code on failure
esp_err_t trigger_image_rotation(rotation_trigger_t trigger);
// As for a rotation at `now`: a wake passes the time it decided on WiFi with
esp_err_t trigger_image_rotation_at(rotation_trigger_t trigger, time_t now);

// Create battery status JSON object with all battery fields
// Returns cJSON object (caller must delete with cJSON_Delete)
// Returns NULL on failure
struct cJSON;
struct cJSON *create_battery_json(void);

// Calculate seconds until the next scheduled rotation wake-up.
// Evaluates the configured cron rules (earliest match wins) and applies the
// quiet-hours mask. Returns CRON_FALLBACK_SEC when no rules are configured.
int get_seconds_until_next_wakeup(void);

// sanitize_hostname() and sanitize_dhcp_hostname()
#include "hostname.h"

// Get unique device ID (MAC address in hex)
// Returns pointer to static buffer containing ID
// Buffer is at least 13 bytes (12 chars + null)
const char *get_device_id(void);

// Get the unique AP SSID for provisioning (e.g. "PhotoFrame - A1B2C")
// Returns pointer to static buffer
const char *get_setup_ap_ssid(void);

// The setup hotspot's WPA2 password: random, new on every boot, and handed
// out only in the setup screen's WiFi QR code. Without one, anyone nearby
// could put up a look-alike "PhotoFrame - ..." hotspot and be sent the home
// WiFi password. 12 characters of 31 (~59 bits), so a recorded setup session
// can't be cracked offline to read that password either.
// esp_random() is only fully random with the radio on, so the first call must
// come after esp_wifi_start() (wifi_provisioning_start_ap() makes it).
const char *get_setup_ap_password(void);

#endif
