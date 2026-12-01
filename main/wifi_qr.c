#include "wifi_qr.h"

#include <stdbool.h>
#include <string.h>

static bool append(char *out, size_t size, size_t *len, const char *s, bool escape)
{
    for (; *s; s++) {
        bool reserved = escape && strchr("\\;,:\"", *s);
        if (*len + (reserved ? 2 : 1) >= size) {
            return false;
        }
        if (reserved) {
            out[(*len)++] = '\\';
        }
        out[(*len)++] = *s;
    }
    out[*len] = '\0';
    return true;
}

size_t wifi_qr_payload(char *out, size_t size, const char *ssid, const char *password)
{
    if (size == 0) {
        return 0;
    }
    size_t len = 0;
    out[0] = '\0';
    if (!append(out, size, &len, "WIFI:T:WPA;S:", false) || !append(out, size, &len, ssid, true) ||
        !append(out, size, &len, ";P:", false) || !append(out, size, &len, password, true) ||
        !append(out, size, &len, ";;", false)) {
        out[0] = '\0';
        return 0;
    }
    return len;
}
