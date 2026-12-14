#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "wifi_mode.h"

// Changes to the saved WiFi setup that span several NVS keys, ordered so that
// power lost between any two writes leaves a frame the owner can reach
// (specs/wifi/WifiSetup.tla). Each ends in a restart, so config_manager may
// keep the running values until then.
//
// Kept free of ESP-IDF headers (bar NVS) so it is host-tested.

// The wake-key hold: forget the network, the setup password and hotspot mode,
// and skip wifi.txt until setup completes. Power lost part-way leaves the
// frame as it was, or in setup.
void wifi_store_forget(void);

// Whether a frame without a network may import wifi.txt from the card: not
// after the wake-key hold, until setup completes
bool wifi_store_sd_import_allowed(void);

// Setup saved a network or the hotspot: the next start shows the setup-complete
// screen, wifi.txt counts again and the setup password is forgotten
void wifi_store_setup_done(void);

// POST /api/wifi/mode, once a new network is saved: the hotspot's password
// and its pending join QR, then reply(), then the mode. The reply is the only
// copy of the password on a board without storage, which shows no join QR,
// so a frame that could not send it, or lost power before the mode was
// written, stays as it was. Returns false, switching nothing, when reply()
// fails.
bool wifi_store_switch_mode(wifi_op_mode_t mode, const char *hotspot_password,
                            bool (*reply)(void *ctx), void *ctx);
