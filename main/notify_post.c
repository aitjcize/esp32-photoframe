#include "notify_post.h"

#include <stdlib.h>
#include <string.h>

#include "board_hal.h"
#include "cJSON.h"
#include "cert_pin.h"
#include "config_manager.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "server_request.h"
#include "utils.h"

static const char *TAG = "notify";

typedef struct {
    char *buf;
    int cap;  // including the trailing NUL
    int len;
    bool overflow;
    bool login;
    tailscale_redirect_t redirect;
} reply_t;

static esp_err_t on_event(esp_http_client_event_t *evt)
{
    reply_t *reply = evt->user_data;
    // A redirect must not carry the login to another server
    if (!reply->login) {
        tailscale_redirect_event(&reply->redirect, evt);
    }
    if (evt->event_id == HTTP_EVENT_ON_DATA && reply->buf) {
        int space = reply->cap - 1 - reply->len;
        if (evt->data_len > space) {
            reply->overflow = true;
        }
        int n = evt->data_len < space ? evt->data_len : space;
        if (n > 0) {
            memcpy(reply->buf + reply->len, evt->data, n);
            reply->len += n;
            reply->buf[reply->len] = '\0';
        }
    }
    return ESP_OK;
}

static char *message(const char *state, const char *ota_channel)
{
    cJSON *root = cJSON_CreateObject();
    const char *name = config_manager_get_device_name();
    bool ok = root &&
              cJSON_AddStringToObject(root, "device_name", name ? name : "ESP32-PhotoFrame") &&
              cJSON_AddStringToObject(root, "device_id", get_device_id()) &&
              cJSON_AddStringToObject(root, "state", state) &&
              cJSON_AddStringToObject(root, "firmware_version", esp_app_get_description()->version);
    // Left out when unknown (#123)
    int battery = board_hal_get_battery_percent();
    if (ok && battery >= 0 && battery <= 100) {
        ok = cJSON_AddNumberToObject(root, "battery_level", battery);
    }
    if (ok && ota_channel) {
        ok = cJSON_AddStringToObject(root, "ota_channel", ota_channel);
    }
    char *json = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    return json;
}

esp_err_t notify_post(const notify_target_t *to, const char *state, notify_result_t *result)
{
    notify_result_t unused;
    if (!result) {
        result = &unused;
    }
    *result = (notify_result_t){0};
    if (to->route == ROUTE_UNAVAILABLE) {
        return ESP_ERR_INVALID_STATE;
    }

    reply_t reply = {.redirect.source = to->route,
                     .login = to->login != NULL,
                     .buf = to->reply,
                     .cap = (int) to->reply_size};
    esp_http_client_config_t config = {
        .url = to->url,
        .if_name = tailscale_interface(to->route),
        .disable_auto_redirect = to->login || tailscale_manage_redirects(),
        .method = HTTP_METHOD_POST,
        .timeout_ms = to->timeout_ms,
        .user_agent = "ESP32-PhotoFrame/1.0",
        .event_handler = on_event,
        .user_data = &reply,
        // The token may be longer than the default 512 bytes allow
        .buffer_size_tx = 2048,
    };
    uint8_t *pin = NULL;
    if (to->accept_any_cert) {
        config.crt_bundle_attach = cert_pin_accept_any;
    } else if (!server_request_trust(&config, to->url, &pin)) {
        return ESP_ERR_NO_MEM;
    }

    char *json = message(state, to->ota_channel);
    esp_http_client_handle_t client = json ? esp_http_client_init(&config) : NULL;
    if (!client) {
        ESP_LOGE(TAG, "Out of memory for the %s notification", state);
        free(json);
        free(pin);
        return ESP_ERR_NO_MEM;
    }
    if (to->login) {
        server_request_login(client, to->login);
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json, strlen(json));

    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        result->status = esp_http_client_get_status_code(client);
        result->reply_len = reply.overflow ? -1 : reply.len;
    }
    esp_http_client_cleanup(client);
    free(json);
    free(pin);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP POST failed: %s", esp_err_to_name(err));
        return err;
    }
    if (result->status != 200) {
        ESP_LOGW(TAG, "The %s notification got HTTP %d", state, result->status);
        return ESP_FAIL;
    }
    return ESP_OK;
}
