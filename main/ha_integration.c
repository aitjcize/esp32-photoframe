#include "ha_integration.h"

#include <stdio.h>
#include <string.h>

#include "config_manager.h"
#include "esp_log.h"
#include "notify_post.h"
#include "ota_manager.h"
#include "request_guard.h"
#include "tailscale.h"

static const char *TAG = "ha_integration";

// A public HA (Nabu Casa, reverse proxy) must pass the CA bundle so its reply
// can't be forged; a LAN one may be self-signed and is trusted like the LAN.
static bool ha_needs_verified_tls(const char *ha_url)
{
    char host[256];
    const char *scheme_end = strstr(ha_url, "://");
    const char *start = scheme_end ? scheme_end + 3 : ha_url;
    size_t len = strcspn(start, "/?#");
    if (len == 0 || len >= sizeof(host)) {
        return true;
    }
    memcpy(host, start, len);
    host[len] = '\0';
    return !request_guard_host_allowed(host, NULL, 0);
}

bool ha_is_configured(void)
{
    return wifi_mode_ha_usable(config_manager_get_wifi_op_mode(), config_manager_get_ha_url());
}

static esp_err_t ha_send_notification(const char *state, const char *log_message, int timeout_ms,
                                      bool *out_should_rotate, ota_request_t *request)
{
    // Rotate unless HA vetoes it; install only if HA asks
    if (out_should_rotate != NULL) {
        *out_should_rotate = true;
    }
    ota_channel_t channel = {0};
    if (request) {
        *request = (ota_request_t){0};
        channel = ota_current_channel();
    }

    const char *ha_url = config_manager_get_ha_url();

    if (!ha_is_configured()) {
        ESP_LOGD(TAG, "HA URL not configured, skipping %s notification", state);
        return ESP_OK;
    }

    char url[512];
    snprintf(url, sizeof(url), "%s/api/esp32_photoframe/notify", ha_url);

    ESP_LOGI(TAG, "%s", log_message);

    // Carries HA's rotation decision
    char reply[160] = {0};
    frame_route_t route = tailscale_notify_route(ha_url, state);
    notify_target_t to = {
        .url = url,
        .route = route,
        .timeout_ms = timeout_ms,
        // Tailscale has already authenticated the device at the other end
        .accept_any_cert = route == ROUTE_TAILSCALE || !ha_needs_verified_tls(ha_url),
        .ota_channel = channel.name,
        .reply = request ? reply : NULL,
        .reply_size = sizeof(reply),
    };
    notify_result_t result;
    esp_err_t err = notify_post(&to, state, &result);
    if (err != ESP_OK) {
        return err;
    }
    if (request && result.reply_len > 0) {
        *request = ha_parse_reply(reply, result.reply_len, channel, out_should_rotate);
    }

    ESP_LOGI(TAG, "%s notification sent to HA successfully", state);
    return ESP_OK;
}

esp_err_t ha_notify_online(bool *out_should_rotate, ota_request_t *request)
{
    return ha_send_notification("online", "Sending online notification to HA", 5000,
                                out_should_rotate, request);
}

esp_err_t ha_notify_offline(void)
{
    return ha_send_notification("offline", "Sending offline notification to HA", 3000, NULL, NULL);
}

esp_err_t ha_notify_key_long_press(void)
{
    if (!ha_is_configured()) {
        return ESP_ERR_INVALID_STATE;
    }
    return ha_send_notification("key_long_press", "Sending KEY long press to HA", 5000, NULL, NULL);
}

esp_err_t ha_notify_update(void)
{
    return ha_send_notification("update", "Sending update notification to HA", 5000, NULL, NULL);
}
