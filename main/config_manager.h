#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "cron.h"
#include "esp_err.h"
#include "nvs.h"
#include "rotation_source.h"
#include "wifi_mode.h"

esp_err_t config_manager_init(void);

// ============================================================================
// General
// ============================================================================

void config_manager_set_device_name(const char *name);
const char *config_manager_get_device_name(void);

void config_manager_set_display_orientation(display_orientation_t orientation);
display_orientation_t config_manager_get_display_orientation(void);

void config_manager_set_display_rotation_deg(int rotation_deg);
int config_manager_get_display_rotation_deg(void);

esp_err_t config_manager_set_timezone(const char *tz);
const char *config_manager_get_timezone(void);

// ============================================================================
// Network
// ============================================================================

// Saves a network and its password. The ssid is erased while the password
// changes, so a power loss leaves the old pair, the new one or none (setup),
// never one network with another's password (specs/wifi).
esp_err_t config_manager_set_wifi_credentials(const char *ssid, const char *password);
const char *config_manager_get_wifi_ssid(void);
const char *config_manager_get_wifi_password(void);

// WiFi operating mode (#90): STA, or the standalone hotspot
void config_manager_set_wifi_op_mode(wifi_op_mode_t mode);
wifi_op_mode_t config_manager_get_wifi_op_mode(void);

// The standalone hotspot's password, "" until one is drawn and saved; setting
// "" drops it, so the next hotspot start draws a new one
void config_manager_set_hotspot_password(const char *password);
const char *config_manager_get_hotspot_password(void);

// The setup hotspot's password, kept until setup finishes; the same rules
void config_manager_set_setup_password(const char *password);
const char *config_manager_get_setup_password(void);

// Whether the hotspot's password still has to be shown on the panel (drawn
// when switching from the web UI or app, shown on the first hotspot start)
void config_manager_set_hotspot_qr_pending(bool pending);
bool config_manager_get_hotspot_qr_pending(void);

// Static IP (instead of DHCP) and DNS override (#43). The DNS override applies
// in both IP modes (empty string = automatic). Values are dotted IPv4 strings.
void config_manager_set_ip_mode(ip_mode_t mode);
ip_mode_t config_manager_get_ip_mode(void);
void config_manager_set_static_ip(const char *ip);
const char *config_manager_get_static_ip(void);
void config_manager_set_static_netmask(const char *mask);
const char *config_manager_get_static_netmask(void);
void config_manager_set_static_gateway(const char *gw);
const char *config_manager_get_static_gateway(void);
void config_manager_set_dns_server(const char *dns);
const char *config_manager_get_dns_server(void);

void config_manager_set_ntp_server(const char *server);
const char *config_manager_get_ntp_server(void);

// ============================================================================
// Device API password
// ============================================================================

// Set the password guarding the device's own HTTP API. Empty disables
//        authentication, which is the default.
// @return ESP_OK once stored; ESP_ERR_INVALID_SIZE if longer than
//         HTTP_PASSWORD_MAX_LEN - 1 bytes; an NVS error if it could not be
//         persisted, in which case the previous password stays in effect.
esp_err_t config_manager_set_http_password(const char *password);

// Current HTTP API password; empty string when authentication is off.
const char *config_manager_get_http_password(void);

// ============================================================================
// Tailscale
// ============================================================================

// Changes take effect on restart. A pending erase must finish before re-enrollment.
typedef enum {
    TAILSCALE_OFF,
    TAILSCALE_ON,
    TAILSCALE_FORGET,
    TAILSCALE_DISCONNECTED,
    TAILSCALE_UNREADABLE  // RAM only. An erase could be pending.
} tailscale_mode_t;
tailscale_mode_t config_manager_get_tailscale(void);
esp_err_t config_manager_set_tailscale(tailscale_mode_t mode);

// ============================================================================
// Home Assistant
// ============================================================================

void config_manager_set_ha_url(const char *url);
const char *config_manager_get_ha_url(void);
// Where the frame reports its status (status_report.h), "" for nowhere.
// ESP_ERR_INVALID_ARG unless it is an http(s) URL or empty.
esp_err_t config_manager_set_status_url(const char *url);
// Copies it whole, whoever changes it meanwhile. False when it is "".
bool config_manager_copy_status_url(char out[STATUS_URL_MAX_LEN]);

// ============================================================================
// Auto Rotate
// ============================================================================

void config_manager_set_auto_rotate(bool enabled);
bool config_manager_get_auto_rotate(void);

int config_manager_get_cron_rule_count(void);

// Returns NULL if index is out of range.
const char *config_manager_get_cron_rule(int index);

// Replaces the rules (rotate_cron from a client without schedules): a rule
// whose text a schedule had stays there, new ones join the first schedule
// (see schedules_carry_rules). Empty/over-long entries are dropped.
esp_err_t config_manager_set_cron_rules(const char *const *rules, int count);
esp_err_t config_manager_set_cron_rules_from_interval(int seconds);

// Held across a whole config change (read, merge, save) by its writers
void config_manager_lock_writes(void);
void config_manager_unlock_writes(void);
// Replaces the schedules (#180), giving those without a valid id one. The
// caller validates them (schedules_from_json). ESP_ERR_INVALID_ARG for none,
// a schedule without rules or too many rules; ESP_ERR_INVALID_SIZE when they
// don't fit in NVS.
esp_err_t config_manager_set_schedules(const schedule_t *s, int count);
int config_manager_get_schedule_count(void);
// The schedules into `out` (room for MAX_CRON_RULES); returns the count
int config_manager_copy_schedules(schedule_t *out);
// schedules_may_manage over the current schedules
bool config_manager_may_manage(const char *url);
// A copy of schedule `index`, for a task the HTTP one may race; false when out
// of range
bool config_manager_copy_schedule(int index, schedule_t *out);
// Schedule `index`'s storage order is sequential
bool config_manager_get_schedule_sequential(int index);

// Compiles the stored rules into `out`; returns the count written (<= max),
// skipping any that fail to parse.
int config_manager_get_compiled_cron_rules(cron_rule_t *out, int max);

// The settings of firmware before schedules: the getters give the first
// schedule's, the setters set every schedule's (clients that don't know
// rotate_schedules, like Home Assistant and the app)
esp_err_t config_manager_set_rotation_mode(rotation_mode_t mode);
// What the first schedule runs: in hotspot mode always STORAGE (wifi_mode.h)
rotation_mode_t config_manager_get_rotation_mode(void);

// Compiles the rules into those whose slots fetch from a URL and those that
// rotate from storage, so the network backoff can spare the latter
void config_manager_get_rules_by_source(cron_rule_t *url, int *n_url, cron_rule_t *storage,
                                        int *n_storage);

// The schedule for a rotation at `now`: the one with the latest slot
// (EARLY_WAKE_TOLERANCE_SEC ahead counts, as a wake may come that early); the
// first with auto-rotate off or when none matches
int config_manager_get_schedule_at(time_t now);
// That schedule copied into `out`, picked and copied in one step so a change
// meanwhile can't mix two schedules; returns what it runs
rotation_mode_t config_manager_copy_schedule_at(time_t now, schedule_t *out);
// What that schedule runs; *schedule (may be NULL) is its index
rotation_mode_t config_manager_get_rotation_mode_at(time_t now, int *schedule);

// ============================================================================
// Auto Rotate - storage
// ============================================================================

esp_err_t config_manager_set_sd_rotation_mode(sd_rotation_mode_t mode);
sd_rotation_mode_t config_manager_get_sd_rotation_mode(void);

void config_manager_set_last_index(int32_t index);
int32_t config_manager_get_last_index(void);

// ============================================================================
// Auto Rotate - URL
// ============================================================================

esp_err_t config_manager_set_image_url(const char *url);
const char *config_manager_get_image_url(void);

// One pinned certificate per server (scheme, host and port). der pins it for
// `server`'s server (a URL on it), replacing that server's; NULL unpins that
// server, or every server when `server` is NULL too. ESP_ERR_INVALID_SIZE when
// the pins would exceed their limits.
esp_err_t config_manager_set_ca_cert_der(const uint8_t *der, size_t len, const char *server);
bool config_manager_has_ca_cert(void);
// Whether `url`'s server has a pin
bool config_manager_ca_cert_covers(const char *url);
// A URL on each pinned server, up to max; returns how many
int config_manager_get_ca_cert_servers(char (*out)[IMAGE_URL_MAX_LEN], int max);
// A private copy of `url`'s server's pin for a request, with the pins'
// generation at the time. *out_len is the pin's length whether or not the
// copy succeeded: NULL with 0 means that server has no pin, NULL with a length
// means out of memory. Caller frees.
uint8_t *config_manager_copy_ca_cert_der(const char *url, size_t *out_len, uint32_t *generation);
// Unpins `url`'s server only if no pin changed since `generation`.
bool config_manager_clear_ca_cert_der_if_unchanged(const char *url, uint32_t generation);
// A save keeps only the servers of these n URLs: until its schedules are
// stored (or the pins settle), new pins need room only beside those servers'
// pins. Nothing is dropped before then, so a reset meanwhile loses no pin.
void config_manager_keep_pins_for(const char *const *urls, int n);
// A copy of every pin before a change that may pin servers, NULL when out of
// memory; settle frees it, putting it back when `restore` and the pins
// changed since.
void *config_manager_pins_snapshot(uint32_t *generation);
void config_manager_pins_settle(void *snapshot, uint32_t generation, bool restore);

esp_err_t config_manager_set_access_token(const char *token);
const char *config_manager_get_access_token(void);

esp_err_t config_manager_set_http_header_key(const char *key);
const char *config_manager_get_http_header_key(void);

esp_err_t config_manager_set_http_header_value(const char *value);
const char *config_manager_get_http_header_value(void);

esp_err_t config_manager_set_save_downloaded_images(bool enabled);
bool config_manager_get_save_downloaded_images(void);

// The ETag of the picture on the panel and the URL it came from. "" means
// "not set" — skip the If-None-Match request header.
void config_manager_set_image_etag(const char *etag, const char *url);
// Anything else drawn forgets it
void config_manager_clear_image_etag(void);
// The ETag for a fetch of `url`: "" unless it came from there
const char *config_manager_get_image_etag(const char *url);

// A boot other than a deep-sleep wake: the ETag goes, as a reset may have
// come between a picture drawn and its ETag stored, or older firmware run
void config_manager_note_reset_boot(void);
// The download scope (download_name.h) of the image URL a frame had when it
// moved to schedules: Downloads copies saved before scopes are its; "" none
const char *config_manager_get_legacy_download_scope(void);

// ============================================================================
// Power
// ============================================================================

void config_manager_set_deep_sleep_enabled(bool enabled);
bool config_manager_get_deep_sleep_enabled(void);

// External modules list Wake first. A built-in radio has one fixed input.
// Boards without module support return no pins and gpio = -1.
typedef struct {
    bool enabled;
    int gpio;
    bool on_connect;  // LINK on connection, otherwise an explicit IO1 write
    char mac[18];     // Optional external module address, AA:BB:CC:DD:EE:FF
} bt_wake_config_t;
const int *config_manager_bt_wake_pins(size_t *count);
bt_wake_config_t config_manager_get_bt_wake(void);
// Called under the config write lock. NULL fields keep their saved values.
esp_err_t config_manager_update_bt_wake(const bool *enabled, const int *gpio, const char *mode,
                                        const char *mac);

void config_manager_set_low_battery_indicator(bool enabled);
bool config_manager_get_low_battery_indicator(void);
void config_manager_set_low_battery_threshold(int percent);
int config_manager_get_low_battery_threshold(void);

// ============================================================================
// AI API Keys
// ============================================================================

void config_manager_set_openai_api_key(const char *key);
const char *config_manager_get_openai_api_key(void);

void config_manager_set_google_api_key(const char *key);
const char *config_manager_get_google_api_key(void);

// ============================================================================
// Firmware updates
// ============================================================================

// ota_store supplies the OTA handle so the channel and offer share a commit.
// Change the live setting through ota_set_channel(), which holds the OTA mutex.
esp_err_t config_manager_set_dev_channel(nvs_handle_t ota, bool dev);
bool config_manager_get_dev_channel(nvs_handle_t ota);

void config_manager_set_auto_update(bool enabled);
bool config_manager_get_auto_update(void);

// ============================================================================
// Debugging
// ============================================================================

void config_manager_set_debug_log_enabled(bool enabled);
bool config_manager_get_debug_log_enabled(void);

// ============================================================================
// Config sync
// ============================================================================

void config_manager_set_config_last_updated(int64_t timestamp);
int64_t config_manager_get_config_last_updated(void);
// Counts the config's touches since boot (not stored)
uint32_t config_manager_get_config_edits(void);
void config_manager_touch_config(void);
// Touches the config; *asked, the edit count a fetch asked at, follows it
// unless another edit came first. Takes the write lock.
void config_manager_touch_config_following(uint32_t *asked);

#endif
