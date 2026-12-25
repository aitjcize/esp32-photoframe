#include "remote_config.h"

#include <stddef.h>
#include <string.h>
#include <strings.h>

// bt_wake_enabled is the server's to switch; how the module is wired is not
static const char *const owner_only[] = {
    "bt_wake_gpio", "bt_wake_mode",   "bt_wake_mac",    "wifi_ssid",  "wifi_password", "ip_mode",
    "static_ip",    "static_netmask", "static_gateway", "dns_server", "ntp_server",
};

bool remote_config_key_is_owner_only(const char *key)
{
    for (size_t i = 0; i < sizeof(owner_only) / sizeof(owner_only[0]); i++) {
        // Case-insensitive like cJSON_GetObjectItem(), so "DNS_SERVER" can't slip past
        if (strcasecmp(key, owner_only[i]) == 0) {
            return true;
        }
    }
    return false;
}
