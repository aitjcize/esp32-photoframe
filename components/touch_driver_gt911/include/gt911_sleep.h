#ifndef GT911_SLEEP_H
#define GT911_SLEEP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The GT911's two I2C addresses; which one it answers on is latched at power-on.
#define GT911_ADDR_PRIMARY 0x5D
#define GT911_ADDR_SECONDARY 0x14

typedef struct {
    void *ctx;
    void (*set_int_low)(void *ctx);
    // 0 when a device ACKs at addr.
    int (*probe)(void *ctx, uint8_t addr);
    // 0 on success.
    int (*write)(void *ctx, uint8_t addr, const uint8_t *buf, size_t len);
} gt911_sleep_ops_t;

// Drive INT low and send the screen-off command (0x05 to 0x8040). INT must stay
// low afterwards: a high level on it wakes the chip. Returns the address that
// took the command, or 0 if none answered (no touch panel, or already asleep).
uint8_t gt911_sleep_sequence(const gt911_sleep_ops_t *ops);

#ifdef __cplusplus
}
#endif

#endif  // GT911_SLEEP_H
