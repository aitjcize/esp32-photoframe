#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_hal_companion.h"

// The Bloomin8 Gen 2 companion MCU (Nations N32) and its I2C parts, free of
// ESP-IDF so the decoding is host-tested. Lines are "AT=...#\n" from the N32
// and "AT+...#\n" from us; some of its replies omit the '#'.

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    N32_OTHER,          // nothing we act on
    N32_BOOT,           // why it powered us: wake
    N32_ALARM_LEFT,     // seconds until its alarm, 0 if none
    N32_ALARM_SET,      // SETCRON answered: ok
    N32_POWER_OFF,      // POWEROFF or SHUTDOWN answered: ok
    N32_BT_MAC,         // its radio's address: ok, mac
    N32_NAME_SET,       // SETNAME answered: ok
    N32_BATTERY_QUERY,  // wants AT+BATT
    N32_POWER_KEY,      // pressed once while we run
    N32_RESTORE,        // held for 10 s twice
} n32_type_t;

typedef struct {
    n32_type_t type;
    bool ok;
    board_hal_wake_t wake;
    uint32_t seconds;
    char mac[18];  // "AA:BB:CC:DD:EE:FF"
} n32_msg_t;

n32_msg_t n32_parse(const char *line);

// Collects UART bytes into lines; an overlong line is dropped whole
typedef struct {
    char text[128];
    size_t len;
    bool overflow;
} n32_line_t;

// @return true when `line->text` holds a complete, non-empty line
bool n32_line_push(n32_line_t *line, char c);

// ETA9002 fuel gauge, registers 0-3
// @return false while it has no reading yet
bool eta9002_decode(const uint8_t regs[4], int *percent, int *millivolts);

// Too little charge left for another scheduled wake. The N32 powers the frame
// on again by itself once it is above this.
//
// @param percent -1 if unknown, which is not flat
bool n32_battery_flat(int percent, bool external_power);

// Write the vendor firmware's charging limits to the ETA69631. The N32 never
// does, and a battery that ran out resets them.
//
// @return false if a transfer failed or another chip answered
bool eta69631_setup(bool (*read)(uint8_t reg, uint8_t *value),
                    bool (*write)(uint8_t reg, uint8_t value));

// ETA69631 charger (BQ25601 register layout), status register 0x08
bool eta69631_power_good(uint8_t status);
bool eta69631_charging(uint8_t status);

#ifdef __cplusplus
}
#endif
