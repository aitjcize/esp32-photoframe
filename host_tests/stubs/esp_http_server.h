#pragma once

#include <stddef.h>

#include "esp_err.h"

typedef struct {
    const char *channel;
    const char *version;
} httpd_req_t;

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *key, char *buf, size_t size);
