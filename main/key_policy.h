#ifndef KEY_POLICY_H
#define KEY_POLICY_H

#include <stdbool.h>
#include <stdint.h>

// What a press of the KEY (rotate) button means, by how long it was held.
// ESP-IDF-free so the host tests can run it.

#define KEY_PRESS_MIN_MS 50     // shorter is contact bounce
#define KEY_LONG_PRESS_MS 1500  // from here a press is a long press
#define KEY_PRESS_MAX_MS 5000   // longer is a stuck or leaned-on key

typedef enum {
    KEY_PRESS_NOISE,    // under KEY_PRESS_MIN_MS
    KEY_PRESS_SHORT,    // rotate, as always
    KEY_PRESS_LONG,     // tell Home Assistant (heart back)
    KEY_PRESS_IGNORED,  // over KEY_PRESS_MAX_MS
} key_press_kind_t;

key_press_kind_t key_press_kind(uint32_t held_ms);

typedef enum {
    KEY_WAKE_PENDING,  // still held, not yet long
    KEY_WAKE_SHORT,    // released before it became a long press
    KEY_WAKE_LONG,     // held long enough: a long press, without waiting for release
} key_wake_kind_t;

// After a wake by KEY: the key's state and how long it has been down (the
// time since boot is close enough, the press woke the chip).
key_wake_kind_t key_wake_kind(bool still_held, uint32_t held_ms);

#endif
