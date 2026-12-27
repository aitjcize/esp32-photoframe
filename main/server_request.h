#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_http_client.h"
#include "rotation_source.h"

// What every request to a schedule's own server shares: the image, its
// thumbnail and the status reports. Never use the login for another server's
// URL.

// Adds the schedule's access token and custom header. The token wins over a
// custom Authorization header.
void server_request_login(esp_http_client_handle_t client, const schedule_t *sched);

// Trusts `url`'s pinned certificate, or else the CA bundle. `*pin` is the
// caller's to free after the request. False when the pin can't be loaded: the
// request must not be made then.
bool server_request_trust(esp_http_client_config_t *config, const char *url, uint8_t **pin);
