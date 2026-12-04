#include "gt911_sleep.h"

#define GT911_REG_COMMAND 0x8040
#define GT911_CMD_SCREEN_OFF 0x05

uint8_t gt911_sleep_sequence(const gt911_sleep_ops_t *ops)
{
    // The datasheet requires INT low before the command.
    ops->set_int_low(ops->ctx);

    static const uint8_t addrs[] = {GT911_ADDR_PRIMARY, GT911_ADDR_SECONDARY};
    static const uint8_t cmd[] = {GT911_REG_COMMAND >> 8, GT911_REG_COMMAND & 0xFF,
                                  GT911_CMD_SCREEN_OFF};
    for (size_t i = 0; i < sizeof(addrs); i++) {
        if (ops->probe(ops->ctx, addrs[i]) != 0)
            continue;
        return ops->write(ops->ctx, addrs[i], cmd, sizeof(cmd)) == 0 ? addrs[i] : 0;
    }
    return 0;
}
