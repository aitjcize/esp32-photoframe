#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Request = 12-byte nonce, up to 768 bytes of text and a 16-byte GCM tag.
#define SETUP_NONCE 12
#define SETUP_TAG 16
#define SETUP_TEXT_MAX 768
#define SETUP_CHALLENGE 16
#define SETUP_REPLY_MAX 6144

typedef struct {
    uint8_t request[SETUP_NONCE + SETUP_TEXT_MAX + SETUP_TAG];
    size_t length;
    size_t offset;
    size_t page;
    bool busy;
    bool ready;
} setup_transfer_t;

// A new challenge starts a transaction. Write 1 + fragment, 2 + final
// fragment, or 3 to advance one response page after reading it.
bool setup_begin(setup_transfer_t *t);
bool setup_write(setup_transfer_t *t, const uint8_t *packet, size_t size);
size_t setup_read(setup_transfer_t *t, const uint8_t *reply, size_t length, uint8_t *out,
                  size_t capacity);

// The host queue owns the deadline. A successful authenticated exchange
// cancels it, and a new connection gets its own full grace period.
#define SETUP_AUTH_MS 30000
#define SETUP_RETRY_MS 3000
typedef struct {
    int64_t next_ms;
    bool authenticated;
} setup_deadline_t;

// Returns the next check delay in ms, or zero to disarm.
uint32_t setup_deadline_check(setup_deadline_t *deadline, int64_t now_ms, bool *terminate);

// Only the host task drives disconnect attempts. A new link starts at zero.
void setup_drop_idle(uint8_t *attempts, bool async_failure, void (*disconnect)(void),
                     void (*reset_host)(void));
