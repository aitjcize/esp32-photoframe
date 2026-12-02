// Host-test stub for esp_netif.h: the IPv4 address type and the string
// parser config validation uses, which ESP-IDF implements with inet_pton.
#pragma once

#include <arpa/inet.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t addr;
} esp_ip4_addr_t;

static inline esp_err_t esp_netif_str_to_ip4(const char *src, esp_ip4_addr_t *dst)
{
    struct in_addr a;
    if (src == NULL || dst == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (inet_pton(AF_INET, src, &a) != 1) {
        return ESP_FAIL;
    }
    dst->addr = a.s_addr;
    return ESP_OK;
}

#ifdef __cplusplus
}
#endif
