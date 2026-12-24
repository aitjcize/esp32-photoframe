#pragma once

#include "esp_err.h"

#define CONFIG_ML_DERP_VERIFY_CERT 1
#define CONFIG_ML_PACKET_FILTER_ENFORCE 1
#define CONFIG_ML_LOG_LEVEL_WARN 1
#define CONFIG_ML_MAX_PEERS 16

typedef struct {
    const char *auth_key;
    const char *device_name;
    bool enable_derp, enable_stun, enable_disco;
    uint8_t max_peers;
} microlink_config_t;

typedef enum {
    ML_STATE_CONNECTING,
    ML_STATE_CONNECTED,
    ML_STATE_NEEDS_LOGIN,
    ML_STATE_ERROR,
    ML_STATE_AUTH_FAILED,
} microlink_state_t;
typedef struct {
    microlink_state_t state;
    uint32_t ip;
    const char *login;
} microlink_t;

microlink_t *microlink_init(const microlink_config_t *config);
esp_err_t microlink_start(microlink_t *client);
microlink_state_t microlink_get_state(const microlink_t *client);
uint32_t microlink_get_vpn_ip(const microlink_t *client);
esp_err_t microlink_get_auth_url(microlink_t *client, char *buf, size_t len);
void microlink_ip_to_str(uint32_t ip, char *buf);
uint32_t microlink_resolve(const microlink_t *client, const char *hostname);
