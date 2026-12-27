#ifndef SY6974B_SETUP_H
#define SY6974B_SETUP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Register access, injected so the sequence runs in host tests
typedef struct {
    void *ctx;
    bool (*read)(void *ctx, uint8_t reg, uint8_t *value);
    bool (*write)(void *ctx, uint8_t reg, uint8_t value);
} sy6974b_setup_ops_t;

// Set the charge limits Seeed's firmware uses on every reTerminal: 480 mA into
// the battery (the step below 500 mA), 1 A from USB, and less than that when
// USB sags to 4.1 V. The chip keeps them until it loses all power, as long as
// its watchdog is off, so that goes first. Other bits are left alone, and a
// register that is already right isn't written.
//
// @param old_charge_ma  the charge current that was set before, or -1 if it
//                       wasn't read. May be NULL.
// @return false at the first register that can't be read or written. The rest
//         is then left as it was.
bool sy6974b_setup(const sy6974b_setup_ops_t *ops, int *old_charge_ma);

#ifdef __cplusplus
}
#endif

#endif  // SY6974B_SETUP_H
