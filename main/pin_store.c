#include "pin_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "url_util.h"

int pin_store_find(const pin_store_t *s, const char *url)
{
    if (!url || url[0] == '\0') {
        return -1;
    }
    for (int i = 0; i < s->count; i++) {
        if (url_same_server(url, s->pins[i].server)) {
            return i;
        }
    }
    return -1;
}

static bool kept(const char *server, const char *const *keep, int n_keep)
{
    if (!keep) {
        return true;
    }
    for (int k = 0; k < n_keep; k++) {
        if (keep[k] && keep[k][0] != '\0' && url_same_server(keep[k], server)) {
            return true;
        }
    }
    return false;
}

// enforce: the limits on the pins kept; without, only the slots
static int put(pin_store_t *s, const char *url, const uint8_t *der, size_t len,
               const char *const *keep, int n_keep, bool enforce)
{
    if (!url || url[0] == '\0' || strlen(url) >= IMAGE_URL_MAX_LEN || !der || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int i = pin_store_find(s, url);
    int count = 1;
    size_t bytes = len;
    for (int j = 0; j < s->count; j++) {
        if (j != i && kept(s->pins[j].server, keep, n_keep)) {
            count++;
            bytes += s->pins[j].len;
        }
    }
    if ((i < 0 && s->count >= PIN_STORE_SLOTS) ||
        (enforce && (count > PIN_STORE_MAX || bytes > PIN_STORE_MAX_BYTES))) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *copy = malloc(len);
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, der, len);
    if (i < 0) {
        i = s->count++;
    } else {
        free(s->pins[i].der);
    }
    snprintf(s->pins[i].server, sizeof(s->pins[i].server), "%s", url);
    s->pins[i].der = copy;
    s->pins[i].len = len;
    return ESP_OK;
}

int pin_store_put(pin_store_t *s, const char *url, const uint8_t *der, size_t len,
                  const char *const *keep, int n_keep)
{
    return put(s, url, der, len, keep, n_keep, true);
}

static void drop(pin_store_t *s, int i)
{
    free(s->pins[i].der);
    memmove(&s->pins[i], &s->pins[i + 1], sizeof(pin_t) * (size_t) (s->count - i - 1));
    s->count--;
    memset(&s->pins[s->count], 0, sizeof(pin_t));
}

bool pin_store_remove(pin_store_t *s, const char *url)
{
    int i = pin_store_find(s, url);
    if (i < 0) {
        return false;
    }
    drop(s, i);
    return true;
}

void pin_store_clear(pin_store_t *s)
{
    for (int i = 0; i < s->count; i++) {
        free(s->pins[i].der);
    }
    memset(s, 0, sizeof(*s));
}

int pin_store_keep_used(pin_store_t *s, const char *const *urls, int n)
{
    int dropped = 0;
    for (int i = s->count - 1; i >= 0; i--) {
        bool used = false;
        for (int u = 0; u < n && !used; u++) {
            used = urls[u] && urls[u][0] != '\0' && url_same_server(urls[u], s->pins[i].server);
        }
        if (!used) {
            drop(s, i);
            dropped++;
        }
    }
    return dropped;
}

bool pin_store_copy(pin_store_t *dst, const pin_store_t *src)
{
    memset(dst, 0, sizeof(*dst));
    for (int i = 0; i < src->count; i++) {
        if (put(dst, src->pins[i].server, src->pins[i].der, src->pins[i].len, NULL, 0, false) !=
            ESP_OK) {
            pin_store_clear(dst);
            return false;
        }
    }
    return true;
}

uint8_t *pin_store_serialize(const pin_store_t *s, size_t *out_len)
{
    size_t len = 1;
    for (int i = 0; i < s->count; i++) {
        len += 2 + strlen(s->pins[i].server) + 2 + s->pins[i].len;
    }
    uint8_t *blob = malloc(len);
    if (!blob) {
        return NULL;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t) s->count;
    for (int i = 0; i < s->count; i++) {
        size_t sl = strlen(s->pins[i].server);
        *p++ = (uint8_t) (sl >> 8);
        *p++ = (uint8_t) sl;
        memcpy(p, s->pins[i].server, sl);
        p += sl;
        *p++ = (uint8_t) (s->pins[i].len >> 8);
        *p++ = (uint8_t) s->pins[i].len;
        memcpy(p, s->pins[i].der, s->pins[i].len);
        p += s->pins[i].len;
    }
    *out_len = len;
    return blob;
}

bool pin_store_parse(pin_store_t *s, const uint8_t *blob, size_t len)
{
    memset(s, 0, sizeof(*s));
    if (!blob || len < 1) {
        return false;
    }
    const uint8_t *p = blob, *end = blob + len;
    int count = *p++;
    for (int i = 0; i < count; i++) {
        char server[IMAGE_URL_MAX_LEN];
        if (end - p < 2) {
            goto bad;
        }
        size_t sl = ((size_t) p[0] << 8) | p[1];
        p += 2;
        if (sl >= sizeof(server) || (size_t) (end - p) < sl + 2) {
            goto bad;
        }
        memcpy(server, p, sl);
        server[sl] = '\0';
        p += sl;
        size_t dl = ((size_t) p[0] << 8) | p[1];
        p += 2;
        if ((size_t) (end - p) < dl || put(s, server, p, dl, NULL, 0, false) != ESP_OK) {
            goto bad;
        }
        p += dl;
    }
    if (p == end) {
        return true;
    }
bad:
    pin_store_clear(s);
    return false;
}
