#include "hostname.h"

#include <stdbool.h>
#include <string.h>

void sanitize_hostname(const char *device_name, char *hostname, size_t max_len)
{
    size_t i = 0, j = 0;
    bool last_was_hyphen = false;

    while (device_name[i] != '\0' && j < max_len - 1) {
        char c = device_name[i];

        if ((c >= 'A' && c <= 'Z')) {
            // Uppercase: convert to lowercase
            hostname[j++] = c + 32;
            last_was_hyphen = false;
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            // Lowercase letters and digits: keep as-is
            hostname[j++] = c;
            last_was_hyphen = false;
        } else if (!last_was_hyphen && j > 0) {
            // Replace spaces and special characters with hyphen
            // But avoid leading hyphens or consecutive hyphens
            hostname[j++] = '-';
            last_was_hyphen = true;
        }

        i++;
    }

    // Remove trailing hyphen if present
    if (j > 0 && hostname[j - 1] == '-') {
        j--;
    }

    hostname[j] = '\0';

    // If result is empty, use default
    if (j == 0) {
        strncpy(hostname, "photoframe", max_len - 1);
        hostname[max_len - 1] = '\0';
    }
}

void sanitize_dhcp_hostname(const char *device_name, char *hostname, size_t max_len)
{
    size_t i = 0, j = 0;

    while (device_name[i] != '\0' && j < max_len - 1) {
        char c = device_name[i];

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            hostname[j++] = c;
        }

        i++;
    }

    hostname[j] = '\0';

    // If result is empty, use default
    if (j == 0) {
        strncpy(hostname, "PhotoFrame", max_len - 1);
        hostname[max_len - 1] = '\0';
    }
}

size_t hostname_own_names(const char *device_name, const char *default_name, char *mdns_name,
                          char *dhcp_name, size_t size)
{
    sanitize_hostname(device_name, mdns_name, size);
    sanitize_dhcp_hostname(device_name, dhcp_name, size);
    char default_host[64];
    sanitize_hostname(default_name, default_host, sizeof(default_host));
    return strcmp(mdns_name, default_host) == 0 ? 0 : 2;
}
