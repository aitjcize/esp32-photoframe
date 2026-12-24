#include "ha_integration.h"

#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "cert_pin.h"
#include "config_manager.h"
#include "display_manager.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_manager.h"
#include "request_guard.h"
#include "tailscale.h"
#include "utils.h"

static const char *TAG = "ha_integration";

// Collects the notify response body, which carries HA's rotation decision
typedef struct {
    char *buf;
    int cap;  // buffer size including the trailing NUL
    int len;
    bool overflow;
    tailscale_redirect_t redirect;
} ha_response_buf_t;

static esp_err_t ha_http_event_handler(esp_http_client_event_t *evt)
{
    ha_response_buf_t *rb = evt->user_data;
    tailscale_redirect_event(&rb->redirect, evt);
    if (evt->event_id == HTTP_EVENT_ON_DATA && rb->buf) {
        int space = rb->cap - 1 - rb->len;
        if (evt->data_len > space) {
            rb->overflow = true;
        }
        int n = evt->data_len < space ? evt->data_len : space;
        if (n > 0) {
            memcpy(rb->buf + rb->len, evt->data, n);
            rb->len += n;
            rb->buf[rb->len] = '\0';
        }
    }
    return ESP_OK;
}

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

    frame_route_t route = tailscale_ha_route(ha_url, state);
    if (route == ROUTE_UNAVAILABLE) {
        return ESP_ERR_INVALID_STATE;
    }
    char url[512];
    snprintf(url, sizeof(url), "%s/api/esp32_photoframe/notify", ha_url);

    ESP_LOGI(TAG, "%s", log_message);

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        ESP_LOGE(TAG, "Failed to create JSON object");
        return ESP_FAIL;
    }

    const char *device_name = config_manager_get_device_name();
    cJSON_AddStringToObject(root, "device_name", device_name ? device_name : "ESP32-PhotoFrame");
    cJSON_AddStringToObject(root, "device_id", get_device_id());
    cJSON_AddStringToObject(root, "state", state);
    if (channel.name && !cJSON_AddStringToObject(root, "ota_channel", channel.name)) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);

    if (json_str == NULL) {
        ESP_LOGE(TAG, "Failed to serialize JSON");
        return ESP_FAIL;
    }

    char resp_body[160] = {0};
    ha_response_buf_t rb = {.redirect.source = route,
                            .buf = request ? resp_body : NULL,
                            .cap = sizeof(resp_body),
                            .len = 0};

    esp_http_client_config_t config = {
        .url = url,
        .if_name = tailscale_interface(route),
        .disable_auto_redirect = tailscale_manage_redirects(),
        .method = HTTP_METHOD_POST,
        .timeout_ms = timeout_ms,
        .user_agent = "ESP32-PhotoFrame/1.0",
        .event_handler = ha_http_event_handler,
        .user_data = &rb,
    };
    // Tailscale has already authenticated the device at the other end
    config.crt_bundle_attach = route != ROUTE_TAILSCALE && ha_needs_verified_tls(ha_url)
                                   ? esp_crt_bundle_attach
                                   : cert_pin_accept_any;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        free(json_str);
        return ESP_FAIL;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json_str, strlen(json_str));

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);

    esp_http_client_cleanup(client);
    free(json_str);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP POST failed: %s", esp_err_to_name(err));
        return err;
    }

    if (status_code != 200) {
        ESP_LOGW(TAG, "HA returned HTTP %d", status_code);
        return ESP_FAIL;
    }

    if (request && !rb.overflow && rb.len > 0) {
        *request = ha_parse_reply(resp_body, rb.len, channel, out_should_rotate);
    }

    ESP_LOGI(TAG, "%s notification sent to HA successfully",
             state && strlen(state) > 0 ? state : "online");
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

esp_err_t ha_notify_update(void)
{
    return ha_send_notification("update", "Sending update notification to HA", 5000, NULL, NULL);
}
