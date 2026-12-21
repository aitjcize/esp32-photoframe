#ifndef PIN_STORE_H
#define PIN_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

// The certificates pinned for self-signed servers, one per server (scheme,
// host and port): each schedule's URL is checked with its own server's pin.
// Plain data and no ESP-IDF, so the host tests run it.

#define PIN_STORE_MAX 7                 // one per schedule at most
#define PIN_STORE_MAX_BYTES (6 * 1024)  // the DER of every pin, within NVS
// A save may hold the pins it drops until its schedules are stored
#define PIN_STORE_SLOTS (2 * PIN_STORE_MAX)

typedef struct {
    char server[IMAGE_URL_MAX_LEN];  // a URL on the server
    uint8_t *der;
    size_t len;
} pin_t;

typedef struct {
    pin_t pins[PIN_STORE_SLOTS];
    int count;
} pin_store_t;

// Index of the pin for `url`'s server, or -1
int pin_store_find(const pin_store_t *s, const char *url);

// Sets `url`'s server's pin to a copy of der. ESP_ERR_NO_MEM when out of
// memory; ESP_ERR_INVALID_SIZE when the pins would exceed the limits, counting
// only the pins of servers the n_keep URLs are on (all with keep NULL): the
// others go once a save is stored. The store is unchanged on failure.
int pin_store_put(pin_store_t *s, const char *url, const uint8_t *der, size_t len,
                  const char *const *keep, int n_keep);

// Drops `url`'s server's pin; false when there was none
bool pin_store_remove(pin_store_t *s, const char *url);

void pin_store_clear(pin_store_t *s);

// Drops every pin whose server none of the n URLs is on; returns how many
int pin_store_keep_used(pin_store_t *s, const char *const *urls, int n);

// A deep copy; false when out of memory (dst is then empty)
bool pin_store_copy(pin_store_t *dst, const pin_store_t *src);

// The pins as one blob: u8 count, then per pin u16 server length, server,
// u16 DER length, DER. Caller frees; NULL when out of memory.
uint8_t *pin_store_serialize(const pin_store_t *s, size_t *out_len);

// False when the blob is malformed or out of memory (s is then empty)
bool pin_store_parse(pin_store_t *s, const uint8_t *blob, size_t len);

#endif
