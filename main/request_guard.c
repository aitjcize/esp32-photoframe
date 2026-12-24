#include "request_guard.h"

#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#define HOST_MAX 256

// Lowercase host without port or trailing dot into out; false if it doesn't fit
static bool normalize_host(const char *host, char *out, size_t out_size, bool *is_ipv6)
{
    *is_ipv6 = false;
    size_t len = strlen(host);
    if (len == 0 || len >= out_size) {
        return false;
    }
    if (host[0] == '[') {
        const char *end = strchr(host, ']');
        if (!end) {
            return false;
        }
        *is_ipv6 = true;
        len = (size_t) (end - host) + 1;
    } else {
        const char *colon = strchr(host, ':');
        if (colon) {
            len = (size_t) (colon - host);
        }
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (char) tolower((unsigned char) host[i]);
    }
    if (len > 0 && out[len - 1] == '.') {
        len--;
    }
    out[len] = '\0';
    return len > 0;
}

static bool is_ipv4(const char *s)
{
    int octets = 0;
    while (*s) {
        if (!isdigit((unsigned char) *s)) {
            return false;
        }
        unsigned value = 0;
        int digits = 0;
        while (isdigit((unsigned char) *s)) {
            value = value * 10 + (unsigned) (*s++ - '0');
            if (++digits > 3 || value > 255) {
                return false;
            }
        }
        octets++;
        if (*s == '.') {
            s++;
            if (!*s) {
                return false;
            }
        } else if (*s) {
            return false;
        }
    }
    return octets == 4;
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    return n > m && strcmp(s + n - m, suffix) == 0;
}

bool request_guard_host_allowed(const char *host, const char *const *own_names, size_t own_count)
{
    char name[HOST_MAX];
    bool is_ipv6;
    if (!host || !normalize_host(host, name, sizeof(name), &is_ipv6)) {
        return false;
    }
    if (is_ipv6 || is_ipv4(name)) {
        return true;
    }
    const char *dot = strchr(name, '.');
    if (!dot) {
        return true;  // single label: resolved only on the local network
    }
    static const char *const private_suffixes[] = {".local",    ".lan",       ".home",
                                                   ".internal", ".home.arpa", ".localdomain"};
    for (size_t i = 0; i < sizeof(private_suffixes) / sizeof(private_suffixes[0]); i++) {
        if (ends_with(name, private_suffixes[i])) {
            return true;
        }
    }
    size_t label_len = (size_t) (dot - name);
    for (size_t i = 0; i < own_count; i++) {
        const char *own = own_names[i];
        if (own && strlen(own) == label_len && strncasecmp(name, own, label_len) == 0) {
            return true;
        }
    }
    return false;
}

bool request_guard_tailnet_host(const char *host)
{
    char name[HOST_MAX];
    bool is_ipv6;
    return host && normalize_host(host, name, sizeof(name), &is_ipv6) && ends_with(name, ".ts.net");
}

bool request_guard_origin_allowed(const char *origin, const char *host)
{
    if (!origin) {
        return true;
    }
    const char *hostport = NULL;
    if (strncasecmp(origin, "http://", 7) == 0) {
        hostport = origin + 7;
    } else if (strncasecmp(origin, "https://", 8) == 0) {
        hostport = origin + 8;
    } else {
        return false;  // "null" (sandboxed page, file://) or malformed
    }
    if (!host) {
        return false;
    }
    size_t len = strcspn(hostport, "/");
    return len == strlen(host) && strncasecmp(hostport, host, len) == 0;
}
