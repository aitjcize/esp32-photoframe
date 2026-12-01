#include "http_auth.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

// Kept free of ESP-IDF headers (including mbedtls) so the whole credential
// path can be exercised by host tests rather than only on device.

#define BASIC_PREFIX "Basic "
// "username:password" for the longest password we accept, plus room for a
// generous username. Anything longer cannot be a credential we would match.
#define DECODED_MAX 192

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

// Decodes standard base64 into out (NUL-terminated). Returns the decoded
// length, or -1 on any malformed input or overflow. Rejects embedded NULs so a
// truncated credential cannot compare equal to a shorter secret.
static int b64_decode(const char *in, char *out, size_t out_size)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t written = 0;

    for (const char *p = in; *p != '\0'; p++) {
        if (*p == '=') {
            break;  // padding: nothing meaningful follows
        }
        int v = b64_value(*p);
        if (v < 0) {
            return -1;
        }
        acc = (acc << 6) | (uint32_t) v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            char decoded = (char) ((acc >> bits) & 0xFF);
            if (decoded == '\0' || written + 1 >= out_size) {
                return -1;
            }
            out[written++] = decoded;
        }
    }

    out[written] = '\0';
    return (int) written;
}

// Length-safe, data-independent comparison.
static bool constant_time_equal(const char *a, const char *b)
{
    size_t alen = strlen(a);
    size_t blen = strlen(b);
    unsigned char diff = (unsigned char) ((alen ^ blen) != 0);
    for (size_t i = 0; i < alen; i++) {
        diff |= (unsigned char) (a[i] ^ b[i < blen ? i : 0]);
    }
    return diff == 0;
}

bool http_auth_header_matches(const char *auth_header, const char *expected)
{
    if (expected == NULL || expected[0] == '\0') {
        return true;  // authentication disabled
    }
    if (auth_header == NULL) {
        return false;
    }
    if (strncasecmp(auth_header, BASIC_PREFIX, strlen(BASIC_PREFIX)) != 0) {
        return false;
    }

    char decoded[DECODED_MAX];
    if (b64_decode(auth_header + strlen(BASIC_PREFIX), decoded, sizeof(decoded)) < 0) {
        return false;
    }

    // "username:password" -- the username is not checked. A password may
    // itself contain ':', so split on the first one only.
    const char *sep = strchr(decoded, ':');
    if (sep == NULL) {
        return false;
    }
    return constant_time_equal(sep + 1, expected);
}

// ---------------------------------------------------------------------------
// Brute-force limiter

#define LIMITER_SLOTS 8

typedef struct {
    bool used;
    uint8_t addr[HTTP_AUTH_ADDR_LEN];
    uint32_t failures;
    int64_t locked_until_ms;
    int64_t last_seen_ms;
} limiter_slot_t;

static limiter_slot_t s_slots[LIMITER_SLOTS];

// Wrong passwords from every client together (see http_auth.h)
static uint32_t s_global_failures;
static int64_t s_global_window_start_ms;
static int64_t s_global_locked_until_ms;

// Clients that gave the right password recently
#define TRUSTED_SLOTS 4
typedef struct {
    bool used;
    uint8_t addr[HTTP_AUTH_ADDR_LEN];
    int64_t last_success_ms;
} trusted_slot_t;
static trusted_slot_t s_trusted[TRUSTED_SLOTS];

static int64_t lockout_for(uint32_t failures, uint32_t free_failures)
{
    // 30 s after the first failure past the free ones, doubling from there.
    uint32_t extra = failures - free_failures - 1;
    int64_t lockout = HTTP_AUTH_LOCKOUT_BASE_MS;
    while (extra-- > 0 && lockout < HTTP_AUTH_LOCKOUT_MAX_MS) {
        lockout *= 2;
    }
    return lockout > HTTP_AUTH_LOCKOUT_MAX_MS ? HTTP_AUTH_LOCKOUT_MAX_MS : lockout;
}

static bool is_trusted(const uint8_t *addr, int64_t now_ms)
{
    for (int i = 0; i < TRUSTED_SLOTS; i++) {
        if (s_trusted[i].used && memcmp(s_trusted[i].addr, addr, HTTP_AUTH_ADDR_LEN) == 0) {
            return now_ms - s_trusted[i].last_success_ms < HTTP_AUTH_TRUSTED_MS;
        }
    }
    return false;
}

static void remember_trusted(const uint8_t *addr, int64_t now_ms)
{
    trusted_slot_t *slot = NULL;
    for (int i = 0; i < TRUSTED_SLOTS; i++) {
        if (s_trusted[i].used && memcmp(s_trusted[i].addr, addr, HTTP_AUTH_ADDR_LEN) == 0) {
            slot = &s_trusted[i];
            break;
        }
    }
    if (!slot) {
        // A free slot, else the one that signed in longest ago
        slot = &s_trusted[0];
        for (int i = 0; i < TRUSTED_SLOTS; i++) {
            if (!s_trusted[i].used) {
                slot = &s_trusted[i];
                break;
            }
            if (s_trusted[i].last_success_ms < slot->last_success_ms) {
                slot = &s_trusted[i];
            }
        }
        slot->used = true;
        memcpy(slot->addr, addr, HTTP_AUTH_ADDR_LEN);
    }
    slot->last_success_ms = now_ms;
}

static limiter_slot_t *limiter_find(const uint8_t *addr)
{
    for (int i = 0; i < LIMITER_SLOTS; i++) {
        if (s_slots[i].used && memcmp(s_slots[i].addr, addr, HTTP_AUTH_ADDR_LEN) == 0) {
            return &s_slots[i];
        }
    }
    return NULL;
}

bool http_auth_limiter_allowed(const uint8_t *addr, int64_t now_ms, int64_t *retry_after_ms)
{
    limiter_slot_t *slot = limiter_find(addr);
    int64_t until = 0;
    if (slot && now_ms < slot->locked_until_ms) {
        until = slot->locked_until_ms;
    } else if (now_ms < s_global_locked_until_ms && !is_trusted(addr, now_ms)) {
        until = s_global_locked_until_ms;
    }
    if (until == 0) {
        return true;
    }
    if (retry_after_ms) {
        *retry_after_ms = until - now_ms;
    }
    return false;
}

void http_auth_limiter_record(const uint8_t *addr, bool success, int64_t now_ms)
{
    limiter_slot_t *slot = limiter_find(addr);
    if (success) {
        if (slot) {
            slot->used = false;
        }
        remember_trusted(addr, now_ms);
        return;
    }

    // Every wrong password counts toward the global budget, from any client
    if (s_global_failures == 0 || now_ms - s_global_window_start_ms >= HTTP_AUTH_GLOBAL_WINDOW_MS) {
        if (now_ms >= s_global_locked_until_ms) {
            s_global_failures = 0;
            s_global_window_start_ms = now_ms;
        }
    }
    s_global_failures++;
    if (s_global_failures > HTTP_AUTH_GLOBAL_FREE_FAILURES) {
        s_global_locked_until_ms =
            now_ms + lockout_for(s_global_failures, HTTP_AUTH_GLOBAL_FREE_FAILURES);
    }

    if (slot == NULL) {
        // Take a free slot, else evict the client seen least recently that
        // isn't locked out: rotating addresses must not free a locked one. With
        // every slot locked, this client is held by the global budget alone.
        for (int i = 0; i < LIMITER_SLOTS; i++) {
            limiter_slot_t *s = &s_slots[i];
            if (!s->used) {
                slot = s;
                break;
            }
            if (now_ms >= s->locked_until_ms &&
                (slot == NULL || s->last_seen_ms < slot->last_seen_ms)) {
                slot = s;
            }
        }
        if (slot == NULL) {
            return;
        }
        memset(slot, 0, sizeof(*slot));
        slot->used = true;
        memcpy(slot->addr, addr, HTTP_AUTH_ADDR_LEN);
    }

    slot->failures++;
    slot->last_seen_ms = now_ms;
    if (slot->failures > HTTP_AUTH_FREE_FAILURES) {
        slot->locked_until_ms = now_ms + lockout_for(slot->failures, HTTP_AUTH_FREE_FAILURES);
    }
}

void http_auth_limiter_reset(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    memset(s_trusted, 0, sizeof(s_trusted));
    s_global_failures = 0;
    s_global_window_start_ms = 0;
    s_global_locked_until_ms = 0;
}
