#pragma once

#include <stddef.h>

// The WIFI: QR payload a phone camera joins a WPA network from, with the
// characters the format reserves (\ ; , : ") escaped. Returns its length, or
// 0 if it doesn't fit in size bytes (out is then empty).
size_t wifi_qr_payload(char *out, size_t size, const char *ssid, const char *password);
