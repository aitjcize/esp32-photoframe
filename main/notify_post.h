#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "rotation_source.h"
#include "tailscale.h"

// The one message the frame sends about itself, to Home Assistant
// (ha_integration.h) and to the status update URL (status_report.h).

typedef struct {
    const char *url;
    frame_route_t route;
    int timeout_ms;
    const schedule_t *login;  // of a schedule on the same server; NULL sends none
    bool accept_any_cert;     // never with a login
    const char *ota_channel;  // optional
    char *reply;              // optional, NUL-terminated
    size_t reply_size;
} notify_target_t;

typedef struct {
    int status;     // HTTP, 0 without an answer
    int reply_len;  // -1 when the reply didn't fit
} notify_result_t;

// POSTs {state, device_id, device_name, firmware_version, ...}. ESP_OK only
// for a 200. `result` may be NULL.
esp_err_t notify_post(const notify_target_t *to, const char *state, notify_result_t *result);
