#pragma once

#include "esp_http_server.h"
#include "setup_commands.h"

// Start only on a setup boot, which ends in restart or sleep. Dispatch
// authenticated commands on the setup HTTP task to serialize both paths.
void setup_ble_start(httpd_handle_t server, const char *ssid, const char *password,
                     const setup_actions_t *actions);

// Stop the controller before shutting the setup AP down or sleeping.
void setup_ble_stop(void);
