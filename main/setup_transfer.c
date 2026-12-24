#include "setup_transfer.h"

#include <string.h>

bool setup_begin(setup_transfer_t *t)
{
    if (t->busy) {
        return false;
    }
    *t = (setup_transfer_t){.ready = true};
    return true;
}

bool setup_write(setup_transfer_t *t, const uint8_t *packet, size_t size)
{
    if (t->busy || !size) {
        return false;
    }
    if (packet[0] == 3 && size == 1 && t->page) {
        t->offset += t->page;
        t->page = 0;
        return true;
    }
    if (!t->ready || size < 2 || size > 20 || size - 1 > sizeof(t->request) - t->length ||
        (packet[0] != 1 && packet[0] != 2)) {
        return false;
    }
    memcpy(t->request + t->length, packet + 1, size - 1);
    t->length += size - 1;
    if (packet[0] == 2) {
        t->ready = false;
        // Reserve the high bit of the nonce for the reply.
        if (t->length <= SETUP_NONCE + SETUP_TAG || (t->request[0] & 0x80)) {
            return false;
        }
        t->busy = true;
    }
    return true;
}

size_t setup_read(setup_transfer_t *t, const uint8_t *reply, size_t length, uint8_t *out,
                  size_t capacity)
{
    if (capacity < 2) {
        return 0;
    }
    if (t->busy || t->ready || t->offset >= length) {
        out[0] = t->busy ? 0 : 3;
        return 1;
    }
    size_t remaining = length - t->offset;
    bool more = remaining > capacity - 1;
    size_t count = more ? capacity - 1 : remaining;
    out[0] = more ? 1 : 2;
    memcpy(out + 1, reply + t->offset, count);
    t->page = more ? count : 0;
    return 1 + count;
}

uint32_t setup_deadline_check(setup_deadline_t *deadline, int64_t now_ms, bool *terminate)
{
    *terminate = false;
    if (!deadline->next_ms || deadline->authenticated) {
        return 0;
    }
    if (now_ms >= deadline->next_ms) {
        *terminate = true;
        // Keep a retry armed for both a failed terminate call and a later
        // GAP termination failure. A disconnect cancels it.
        deadline->next_ms = now_ms + SETUP_RETRY_MS;
    }
    return deadline->next_ms - now_ms;
}

void setup_drop_idle(uint8_t *attempts, bool async_failure, void (*disconnect)(void),
                     void (*reset_host)(void))
{
    // NimBLE retains its terminating flag after an asynchronous failure.
    // Allow one retry for a synchronous failure or missing completion.
    if (async_failure || *attempts >= 2) {
        reset_host();
    } else {
        ++*attempts;
        disconnect();
    }
}
