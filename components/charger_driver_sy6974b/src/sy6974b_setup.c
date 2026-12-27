#include "sy6974b_setup.h"

#include <stddef.h>

#define REG_INPUT 0x00     // [4:0] input limit, 100 mA + 100 mA steps
#define REG_CHARGE 0x02    // [5:0] charge current, 60 mA steps
#define REG_WATCHDOG 0x05  // [5:4] watchdog, 0 = off
#define REG_VINDPM 0x06    // [3:0] lowest input voltage, 3.9 V + 100 mV steps

#define CHARGE_MASK 0x3F
#define CHARGE_STEP_MA 60

static const struct {
    uint8_t reg;
    uint8_t mask;
    uint8_t value;
} STEPS[] = {
    {REG_WATCHDOG, 0x30, 0},
    {REG_VINDPM, 0x0F, (4100 - 3900) / 100},
    {REG_INPUT, 0x1F, (1000 - 100) / 100},
    {REG_CHARGE, CHARGE_MASK, 500 / CHARGE_STEP_MA},
};

bool sy6974b_setup(const sy6974b_setup_ops_t *ops, int *old_charge_ma)
{
    if (old_charge_ma) {
        *old_charge_ma = -1;
    }
    for (size_t i = 0; i < sizeof(STEPS) / sizeof(STEPS[0]); i++) {
        uint8_t old;
        if (!ops->read(ops->ctx, STEPS[i].reg, &old)) {
            return false;
        }
        if (STEPS[i].reg == REG_CHARGE && old_charge_ma) {
            *old_charge_ma = (old & CHARGE_MASK) * CHARGE_STEP_MA;
        }
        uint8_t value = (old & ~STEPS[i].mask) | STEPS[i].value;
        if (value != old && !ops->write(ops->ctx, STEPS[i].reg, value)) {
            return false;
        }
    }
    return true;
}
