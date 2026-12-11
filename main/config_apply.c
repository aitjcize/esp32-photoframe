#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "cert_pin.h"
#include "config.h"
#include "config_manager.h"
#include "cron.h"
#include "debug_log.h"
#include "display_manager.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "http_auth.h"
#include "mdns_service.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "remote_config.h"
#include "utils.h"
#include "wifi_manager.h"

// Applying a config object (the device API's POST /api/config and the image
// server's config push), declared in utils.h. Kept apart from the fetch code
// in utils.c so it is host-tested against fakes of the modules it drives.
// Logs under the "utils" tag it always had.
static const char *TAG = "utils";

// Last cert pin error (transient, consumed by HTTP handler on failure response)
static char last_cert_pin_error[256] = {0};

void utils_set_cert_pin_error(const char *msg)
{
    if (msg) {
        strncpy(last_cert_pin_error, msg, sizeof(last_cert_pin_error) - 1);
        last_cert_pin_error[sizeof(last_cert_pin_error) - 1] = '\0';
    } else {
        last_cert_pin_error[0] = '\0';
    }
}

const char *utils_consume_cert_pin_error(void)
{
    static char out[256];
    strncpy(out, last_cert_pin_error, sizeof(out));
    out[sizeof(out) - 1] = '\0';
    last_cert_pin_error[0] = '\0';
    return out;
}

// Last config-validation error (transient, consumed by HTTP handler on failure)
static char last_config_error[256] = {0};

void utils_set_config_error(const char *msg)
{
    if (msg) {
        ESP_LOGW(TAG, "Config validation failed: %s", msg);
        strncpy(last_config_error, msg, sizeof(last_config_error) - 1);
        last_config_error[sizeof(last_config_error) - 1] = '\0';
    } else {
        last_config_error[0] = '\0';
    }
}

const char *utils_consume_config_error(void)
{
    static char out[256];
    strncpy(out, last_config_error, sizeof(out));
    out[sizeof(out) - 1] = '\0';
    last_config_error[0] = '\0';
    return out;
}

// Validates, persists and activates a POSIX TZ rule; on failure `msg` says why.
// Only the shape of the rule is checked. newlib's tzset() reports nothing
// when it can't parse one (it quietly falls back to UTC), and a POSIX parser
// here would only disagree with it in the corners. What is rejected is wrong
// under any grammar: an empty rule, control or non-ASCII bytes, and a rule
// the device would have to truncate.
static esp_err_t apply_timezone(const char *tz, char *msg, size_t msg_len)
{
    if (tz[0] == '\0') {
        snprintf(msg, msg_len, "Time zone must not be empty");
        return ESP_FAIL;
    }
    for (const unsigned char *p = (const unsigned char *) tz; *p != '\0'; p++) {
        if (*p < 0x20 || *p > 0x7e) {
            snprintf(msg, msg_len, "Time zone must be printable ASCII");
            return ESP_FAIL;
        }
    }
    esp_err_t err = config_manager_set_timezone(tz);
    if (err == ESP_ERR_INVALID_SIZE) {
        snprintf(msg, msg_len, "Time zone is too long (max %d characters)", TIMEZONE_MAX_LEN - 1);
        return ESP_FAIL;
    } else if (err != ESP_OK) {
        snprintf(msg, msg_len, "Failed to save the time zone");
        return ESP_FAIL;
    }
    setenv("TZ", tz, 1);
    tzset();
    return ESP_OK;
}

// Rotation schedule: an array of cron expressions. Every rule is validated
// before any is applied; a bad one leaves the existing schedule alone.
static bool apply_rotate_cron(cJSON *item)
{
    int count = cJSON_GetArraySize(item);
    if (count > MAX_CRON_RULES) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Too many schedule rules (max %d)", MAX_CRON_RULES);
        utils_set_config_error(msg);
        return false;
    }
    // An empty schedule is ambiguous (it would silently fall back to
    // hourly rotation, and the empty set can't be restored after a
    // reboot). Turning auto_rotate off is the way to stop rotating.
    if (count == 0) {
        utils_set_config_error("Schedule must contain at least one rule");
        return false;
    }
    const char *rules[MAX_CRON_RULES];
    int n = 0;
    cJSON *el;
    cJSON_ArrayForEach(el, item)
    {
        if (!cJSON_IsString(el)) {
            utils_set_config_error("Schedule rule must be a string");
            return false;
        }
        const char *expr = cJSON_GetStringValue(el);
        if (strlen(expr) >= CRON_RULE_MAX_LEN) {
            utils_set_config_error("Cron expression too long");
            return false;
        }
        cron_rule_t tmp;
        if (!cron_parse(expr, &tmp)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "Invalid cron expression: %s", expr);
            utils_set_config_error(msg);
            return false;
        }
        if (n < MAX_CRON_RULES) {
            rules[n++] = expr;
        }
    }
    config_manager_set_cron_rules(rules, n);
    power_manager_reset_rotate_timer();
    return true;
}

esp_err_t apply_config_from_json(cJSON *root, bool from_remote)
{
    cJSON *item;
    // The fields are independent: a rejected one is reported through
    // utils_set_config_error (the last message wins) and the rest still apply.
    bool had_error = false;

    if (from_remote) {
        // The image server's push (X-Config-Payload, from whatever server the
        // image URL names) sets what that server manages. Moving the frame to
        // another network, DNS server, clock source or Home Assistant is the
        // owner's call, made on the frame itself.
        cJSON *child = root->child;
        while (child) {
            cJSON *next = child->next;
            if (child->string && remote_config_key_is_owner_only(child->string)) {
                ESP_LOGW(TAG, "Ignoring %s in server-pushed config", child->string);
                cJSON_Delete(cJSON_DetachItemViaPointer(root, child));
            }
            child = next;
        }
    }

    // General
    item = cJSON_GetObjectItem(root, "device_name");
    if (item && cJSON_IsString(item)) {
        const char *new_name = cJSON_GetStringValue(item);
        const char *current_name = config_manager_get_device_name();
        if (strcmp(new_name, current_name) != 0) {
            config_manager_set_device_name(new_name);
            mdns_service_update_hostname();
            wifi_manager_update_hostname();
        }
    }

    item = cJSON_GetObjectItem(root, "display_orientation");
    if (item && cJSON_IsString(item)) {
        const char *orient_str = cJSON_GetStringValue(item);
        if (strcmp(orient_str, "portrait") == 0) {
            config_manager_set_display_orientation(DISPLAY_ORIENTATION_PORTRAIT);
        } else {
            config_manager_set_display_orientation(DISPLAY_ORIENTATION_LANDSCAPE);
        }
    }

    item = cJSON_GetObjectItem(root, "display_rotation_deg");
    if (item && cJSON_IsNumber(item)) {
        int deg = item->valueint;
        // Only 0 and 180 are supported: 90/270 swap Paint's logical
        // dimensions, which the panel-size decode paths and dimensionless
        // .epdgz payloads cannot represent (portrait mounting is handled by
        // display_orientation instead)
        if (deg == 0 || deg == 180) {
            config_manager_set_display_rotation_deg(deg);
            display_manager_initialize_paint();
        } else {
            utils_set_config_error("Display rotation must be 0 or 180 degrees");
            had_error = true;
        }
    }

    item = cJSON_GetObjectItem(root, "timezone");
    if (item && cJSON_IsString(item)) {
        char msg[64];
        if (apply_timezone(cJSON_GetStringValue(item), msg, sizeof(msg)) != ESP_OK) {
            utils_set_config_error(msg);
            had_error = true;
        }
    }

    // Network. Advanced network settings (#43): custom NTP server, static IP
    // and DNS override. Addresses are validated before persisting so a typo can't
    // strand the frame on an unreachable address; IP settings apply on the
    // next connect (reboot/wake).
    item = cJSON_GetObjectItem(root, "ntp_server");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ntp_server(cJSON_GetStringValue(item));
        periodic_tasks_force_run(SNTP_TASK_NAME);
        periodic_tasks_check_and_run();
    }

    // Clients PATCH only changed fields, so each static address may arrive on
    // its own (edited while already in static mode) or be absent when the
    // request merely flips ip_mode. Store what's present, then a switch to
    // static validates the effective (request-or-stored) values as a set.
    // An empty string is accepted as "not set" (remote sync mirrors back the
    // full config, including blank static fields on a DHCP device); switching
    // to static mode below still validates the effective set.
    esp_ip4_addr_t parsed;
    item = cJSON_GetObjectItem(root, "static_ip");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static IP address");
            had_error = true;
        } else {
            config_manager_set_static_ip(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "static_netmask");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static netmask");
            had_error = true;
        } else {
            config_manager_set_static_netmask(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "static_gateway");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static gateway");
            had_error = true;
        } else {
            config_manager_set_static_gateway(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "ip_mode");
    if (item && cJSON_IsString(item)) {
        bool want_static = (strcmp(cJSON_GetStringValue(item), "static") == 0);
        if (want_static) {
            bool static_ok = true;
            if (esp_netif_str_to_ip4(config_manager_get_static_ip(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static IP address");
                had_error = true;
                static_ok = false;
            }
            if (esp_netif_str_to_ip4(config_manager_get_static_netmask(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static netmask");
                had_error = true;
                static_ok = false;
            }
            if (esp_netif_str_to_ip4(config_manager_get_static_gateway(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static gateway");
                had_error = true;
                static_ok = false;
            }
            // Leave ip_mode alone unless all three addresses are usable
            if (static_ok) {
                config_manager_set_ip_mode(IP_MODE_STATIC);
            }
        } else {
            config_manager_set_ip_mode(IP_MODE_DHCP);
        }
    }

    item = cJSON_GetObjectItem(root, "dns_server");
    if (item && cJSON_IsString(item)) {
        const char *dns = cJSON_GetStringValue(item);
        if (dns[0] != '\0' && esp_netif_str_to_ip4(dns, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid DNS server address");
            had_error = true;
        } else {
            config_manager_set_dns_server(dns);
        }
    }

    // WiFi. Not on a hotspot frame: joining a network would take its hotspot
    // down; POST /api/wifi/mode switches it to a network (#90).
    cJSON *wifi_ssid_obj = cJSON_GetObjectItem(root, "wifi_ssid");
    cJSON *wifi_password_obj = cJSON_GetObjectItem(root, "wifi_password");
    if (wifi_ssid_obj && cJSON_IsString(wifi_ssid_obj) &&
        config_manager_get_wifi_op_mode() == WIFI_OP_MODE_STA) {
        const char *new_ssid = cJSON_GetStringValue(wifi_ssid_obj);
        const char *new_password = NULL;
        if (wifi_password_obj && cJSON_IsString(wifi_password_obj) &&
            strlen(cJSON_GetStringValue(wifi_password_obj)) > 0) {
            new_password = cJSON_GetStringValue(wifi_password_obj);
        }

        const char *current_ssid = config_manager_get_wifi_ssid();
        if (strcmp(new_ssid, current_ssid) != 0 || new_password != NULL) {
            if (new_password == NULL) {
                new_password = config_manager_get_wifi_password();
            }

            ESP_LOGI(TAG, "WiFi credentials changed, testing connection to: %s", new_ssid);

            esp_err_t err = wifi_manager_connect(new_ssid, new_password);
            if (err == ESP_OK) {
                config_manager_set_wifi_ssid(new_ssid);
                if (wifi_password_obj && cJSON_IsString(wifi_password_obj) &&
                    strlen(cJSON_GetStringValue(wifi_password_obj)) > 0) {
                    config_manager_set_wifi_password(new_password);
                }
                ESP_LOGI(TAG, "Successfully connected and saved WiFi credentials");
            } else {
                ESP_LOGW(TAG, "Failed to connect to new WiFi, reverting to previous credentials");
                wifi_manager_connect(current_ssid, config_manager_get_wifi_password());
                utils_set_config_error(
                    "Failed to connect to WiFi network. Please check SSID and password.");
                had_error = true;
            }
        }
    }

    // Device API password
    // Optional password for the device's own HTTP API (#130). Send "" to
    // disable it again. Never echoed back by GET /api/config.
    // Refuse an over-long one rather than store a truncated prefix: the owner
    // would then be locked out by the very password they typed.
    // Only a client that already passed the password gate may change it. The
    // image server's config push arrives on the frame's own outbound request,
    // with no such check, so a compromised or misconfigured server must not
    // be able to lock the owner out or quietly open the device.
    item = cJSON_GetObjectItem(root, "http_password");
    if (item && from_remote) {
        ESP_LOGW(TAG, "Ignoring http_password in server-pushed config");
    } else if (item && cJSON_IsString(item)) {
        esp_err_t pw_err = config_manager_set_http_password(cJSON_GetStringValue(item));
        if (pw_err == ESP_ERR_INVALID_SIZE) {
            utils_set_config_error("Device password is too long (max 63 bytes)");
            had_error = true;
        } else if (pw_err != ESP_OK) {
            utils_set_config_error("Failed to save the device password");
            had_error = true;
        } else {
            // Lockouts earned against the old password shouldn't outlive it.
            http_auth_limiter_reset();
        }
    }

    // Auto Rotate
    item = cJSON_GetObjectItem(root, "auto_rotate");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_auto_rotate(cJSON_IsTrue(item));
        power_manager_reset_rotate_timer();
    }

    item = cJSON_GetObjectItem(root, "rotate_cron");
    if (item && cJSON_IsArray(item)) {
        if (!apply_rotate_cron(item)) {
            had_error = true;
        }
    } else {
        // Backward compatibility: convert a legacy interval to a cron rule.
        item = cJSON_GetObjectItem(root, "rotate_interval");
        if (item && cJSON_IsNumber(item)) {
            config_manager_set_cron_rules_from_interval(item->valueint);
            power_manager_reset_rotate_timer();
        }
    }

    item = cJSON_GetObjectItem(root, "rotation_mode");
    if (item && cJSON_IsString(item)) {
        const char *mode_str = cJSON_GetStringValue(item);
        rotation_mode_t mode = ROTATION_MODE_STORAGE;
        if (strcmp(mode_str, "url") == 0)
            mode = ROTATION_MODE_URL;
        // Backwards compatibility: accept "sdcard" as alias for "storage"
        if (strcmp(mode_str, "sdcard") == 0)
            mode = ROTATION_MODE_STORAGE;
        config_manager_set_rotation_mode(mode);
    }

    // Auto Rotate - SDCARD
    item = cJSON_GetObjectItem(root, "sd_rotation_mode");
    if (item && cJSON_IsString(item)) {
        const char *mode_str = cJSON_GetStringValue(item);
        sd_rotation_mode_t mode =
            (strcmp(mode_str, "sequential") == 0) ? SD_ROTATION_SEQUENTIAL : SD_ROTATION_RANDOM;
        config_manager_set_sd_rotation_mode(mode);
    }

    // Auto Rotate - URL (with auto-pinning)
    item = cJSON_GetObjectItem(root, "image_url");
    if (item && cJSON_IsString(item)) {
        const char *new_url = cJSON_GetStringValue(item);
        const char *cur_url = config_manager_get_image_url();
        if (!cur_url)
            cur_url = "";

        bool new_is_https = (strncmp(new_url, "https://", 8) == 0);
        bool cur_is_https = (strncmp(cur_url, "https://", 8) == 0);
        bool url_changed = (strcmp(new_url, cur_url) != 0);

        if (url_changed) {
            if (new_is_https) {
                char err_buf[256] = {0};
                esp_err_t pin_ret = cert_pin_fetch_and_store(new_url, err_buf, sizeof(err_buf));
                if (pin_ret != ESP_OK) {
                    ESP_LOGE(TAG, "Cert pin failed, rejecting config: %s", err_buf);
                    utils_set_cert_pin_error(err_buf);
                    had_error = true;
                } else {
                    config_manager_set_image_url(new_url);
                }
            } else {
                if (cur_is_https) {
                    // Downgrading to HTTP/empty: clear the pinned cert
                    cert_pin_clear();
                }
                config_manager_set_image_url(new_url);
            }
        }
    }

    item = cJSON_GetObjectItem(root, "access_token");
    if (item && cJSON_IsString(item)) {
        config_manager_set_access_token(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "http_header_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_http_header_key(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "http_header_value");
    if (item && cJSON_IsString(item)) {
        config_manager_set_http_header_value(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "save_downloaded_images");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_save_downloaded_images(cJSON_IsTrue(item));
    }

    // Home Assistant
    item = cJSON_GetObjectItem(root, "ha_url");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ha_url(cJSON_GetStringValue(item));
    }

    // AI API Keys
    item = cJSON_GetObjectItem(root, "openai_api_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_openai_api_key(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "google_api_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_google_api_key(cJSON_GetStringValue(item));
    }

    // Power
    item = cJSON_GetObjectItem(root, "deep_sleep_enabled");
    if (item && cJSON_IsBool(item)) {
        power_manager_set_deep_sleep_enabled(cJSON_IsTrue(item));
    }

    // Low battery badge
    item = cJSON_GetObjectItem(root, "low_battery_indicator");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_low_battery_indicator(cJSON_IsTrue(item));
    }
    item = cJSON_GetObjectItem(root, "low_battery_threshold");
    if (item && cJSON_IsNumber(item)) {
        if (item->valueint >= LOW_BATTERY_THRESHOLD_MIN &&
            item->valueint <= LOW_BATTERY_THRESHOLD_MAX) {
            config_manager_set_low_battery_threshold(item->valueint);
        } else {
            utils_set_config_error("Low battery threshold must be between 5 and 50 percent");
            had_error = true;
        }
    }

    // Firmware updates: auto_update takes effect at the next daily check
    item = cJSON_GetObjectItem(root, "auto_update");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_auto_update(cJSON_IsTrue(item));
    }

    // Debugging
    item = cJSON_GetObjectItem(root, "debug_log_enabled");
    if (item && cJSON_IsBool(item)) {
        debug_log_set_enabled(cJSON_IsTrue(item));
    }
    return had_error ? ESP_FAIL : ESP_OK;
}
