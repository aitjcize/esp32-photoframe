#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "cron.h"
#include "esp_err.h"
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

void config_manager_set_ntp_server(const char *server);
const char *config_manager_get_ntp_server(void);

// Advanced network settings (#43), same collapsed UI section as the NTP server
// above: static IP (instead of DHCP) and DNS override. The DNS override applies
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
// Auto Rotate
// ============================================================================

void config_manager_set_auto_rotate(bool enabled);
bool config_manager_get_auto_rotate(void);

int config_manager_get_cron_rule_count(void);

// Returns NULL if index is out of range.
const char *config_manager_get_cron_rule(int index);

// Replaces the rule set (caps at MAX_CRON_RULES, drops empty/over-long entries);
// caller should validate expressions with cron_parse() first.
void config_manager_set_cron_rules(const char *const *rules, int count);
void config_manager_set_cron_rules_from_interval(int seconds);

// Compiles the stored rules into `out`; returns the count written (<= max),
// skipping any that fail to parse.
int config_manager_get_compiled_cron_rules(cron_rule_t *out, int max);

void config_manager_set_rotation_mode(rotation_mode_t mode);
// The rotation the frame runs: in hotspot mode always STORAGE (wifi_mode.h)
rotation_mode_t config_manager_get_rotation_mode(void);

// ============================================================================
// Auto Rotate - SDCARD
// ============================================================================

void config_manager_set_sd_rotation_mode(sd_rotation_mode_t mode);
sd_rotation_mode_t config_manager_get_sd_rotation_mode(void);

void config_manager_set_last_index(int32_t index);
int32_t config_manager_get_last_index(void);

// ============================================================================
// Auto Rotate - URL
// ============================================================================

void config_manager_set_image_url(const char *url);
const char *config_manager_get_image_url(void);

void config_manager_set_ca_cert_der(const uint8_t *der, size_t len);
bool config_manager_has_ca_cert(void);
// A private copy of the pin for a request, with the pin's generation at the
// time. *out_len is the pin's length whether or not the copy succeeded:
// NULL with 0 means nothing is pinned, NULL with a length means out of
// memory. Caller frees.
uint8_t *config_manager_copy_ca_cert_der(size_t *out_len, uint32_t *generation);
// Clears the pin only if it is still the one `generation` was taken from.
bool config_manager_clear_ca_cert_der_if_unchanged(uint32_t generation);

void config_manager_set_access_token(const char *token);
const char *config_manager_get_access_token(void);

void config_manager_set_http_header_key(const char *key);
const char *config_manager_get_http_header_key(void);

void config_manager_set_http_header_value(const char *value);
const char *config_manager_get_http_header_value(void);

void config_manager_set_save_downloaded_images(bool enabled);
bool config_manager_get_save_downloaded_images(void);

// ETag captured from the last successful image fetch.
// Empty string means "not set" — skip the If-None-Match request header.
void config_manager_set_image_etag(const char *etag);
const char *config_manager_get_image_etag(void);

// ============================================================================
// Home Assistant
// ============================================================================

void config_manager_set_ha_url(const char *url);
const char *config_manager_get_ha_url(void);

// ============================================================================
// AI API Keys
// ============================================================================

void config_manager_set_openai_api_key(const char *key);
const char *config_manager_get_openai_api_key(void);

void config_manager_set_google_api_key(const char *key);
const char *config_manager_get_google_api_key(void);

// ============================================================================
// Power
// ============================================================================

void config_manager_set_deep_sleep_enabled(bool enabled);
bool config_manager_get_deep_sleep_enabled(void);

void config_manager_set_low_battery_indicator(bool enabled);
bool config_manager_get_low_battery_indicator(void);
void config_manager_set_low_battery_threshold(int percent);
int config_manager_get_low_battery_threshold(void);

// ============================================================================
// Firmware updates
// ============================================================================

void config_manager_set_auto_update(bool enabled);
bool config_manager_get_auto_update(void);

// ============================================================================
// Debugging
// ============================================================================

void config_manager_set_debug_log_enabled(bool enabled);
bool config_manager_get_debug_log_enabled(void);

// ============================================================================
// Config Sync
// ============================================================================

void config_manager_set_config_last_updated(int64_t timestamp);
int64_t config_manager_get_config_last_updated(void);
void config_manager_touch_config(void);

#endif
