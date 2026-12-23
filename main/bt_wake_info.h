#pragma once

#include <stdbool.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

// Tell system-info's readers how to wake the frame over Bluetooth.
//
// @param enabled     nothing is added for a radio that is off
// @param on_connect  a connection wakes it, not a pulse
// @param mac         its address, "" if the owner gave none
void bt_wake_info_add(cJSON *info, bool enabled, bool on_connect, const char *mac);

#ifdef __cplusplus
}
#endif
