#include "server_request.h"

#include <stdio.h>
#include <strings.h>

#include "config.h"
#include "config_manager.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"

static const char *TAG = "server_request";

void server_request_login(esp_http_client_handle_t client, const schedule_t *sched)
{
    bool has_token = sched->access_token[0] != '\0';
    if (has_token) {
        char auth_header[ACCESS_TOKEN_MAX_LEN + 20];
        snprintf(auth_header, sizeof(auth_header), "Bearer %s", sched->access_token);
        esp_http_client_set_header(client, "Authorization", auth_header);
    }
    if (sched->header_key[0] == '\0' || sched->header_value[0] == '\0') {
        return;
    }
    if (has_token && strcasecmp(sched->header_key, "Authorization") == 0) {
        ESP_LOGW(TAG, "Skipping custom Authorization header - access token takes precedence");
        return;
    }
    esp_http_client_set_header(client, sched->header_key, sched->header_value);
}

bool server_request_trust(esp_http_client_config_t *config, const char *url, uint8_t **pin)
{
    *pin = NULL;
    if (strncasecmp(url, "https://", 8) == 0 && config_manager_ca_cert_covers(url)) {
        size_t len = 0;
        uint32_t generation = 0;
        // Own copy: a config request can free the stored pin meanwhile
        *pin = config_manager_copy_ca_cert_der(url, &len, &generation);
        if (!*pin && len > 0) {
            return false;
        }
        if (*pin) {
            config->cert_der = (const char *) *pin;
            config->cert_len = len;
            return true;
        }
    }
    // Also for an http:// URL, in case it redirects to https
    config->crt_bundle_attach = esp_crt_bundle_attach;
    return true;
}
