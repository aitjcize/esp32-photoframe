#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_http_server.h"

// Copy a request header into buf. Returns false when the request has none; one
// too long for buf comes back empty, which the caller rejects.
static inline bool get_header(httpd_req_t *req, const char *name, char *buf, size_t size)
{
    // A length of zero alone cannot distinguish a missing header from an empty one.
    esp_err_t err = httpd_req_get_hdr_value_str(req, name, buf, size);
    if (err == ESP_ERR_NOT_FOUND) {
        return false;
    }
    if (err != ESP_OK) {
        buf[0] = '\0';
    }
    return true;
}
