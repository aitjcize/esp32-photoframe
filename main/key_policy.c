#include "key_policy.h"

key_press_kind_t key_press_kind(uint32_t held_ms)
{
    if (held_ms < KEY_PRESS_MIN_MS) {
        return KEY_PRESS_NOISE;
    }
    if (held_ms < KEY_LONG_PRESS_MS) {
        return KEY_PRESS_SHORT;
    }
    if (held_ms <= KEY_PRESS_MAX_MS) {
        return KEY_PRESS_LONG;
    }
    return KEY_PRESS_IGNORED;
}

key_wake_kind_t key_wake_kind(bool still_held, uint32_t held_ms)
{
    if (!still_held) {
        return KEY_WAKE_SHORT;
    }
    return held_ms >= KEY_LONG_PRESS_MS ? KEY_WAKE_LONG : KEY_WAKE_PENDING;
}
