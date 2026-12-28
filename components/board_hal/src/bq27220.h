#pragma once

#include <stdbool.h>
#include <stdint.h>

// Standard commands return little-endian words. Only current is signed.
typedef bool (*bq27220_read_t)(uint8_t reg, uint8_t data[2]);

static inline int bq27220_word(bq27220_read_t read_reg, uint8_t reg)
{
    uint8_t data[2];
    if (!read_reg(reg, data))
        return -1;
    return data[0] | (data[1] << 8);
}

static inline int bq27220_voltage_mv(bq27220_read_t read_reg)
{
    int mv = bq27220_word(read_reg, 0x08);
    return mv <= 5000 ? mv : -1;
}

static inline int bq27220_percent(bq27220_read_t read_reg)
{
    int percent = bq27220_word(read_reg, 0x2c);
    return percent <= 100 ? percent : -1;
}

static inline bool bq27220_charging(bq27220_read_t read_reg, bool usb)
{
    return usb && (int16_t) bq27220_word(read_reg, 0x14) > 0;
}
