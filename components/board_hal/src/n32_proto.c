#include "n32_proto.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static bool after(const char *line, const char *prefix, const char **rest)
{
    size_t n = strlen(prefix);
    if (strncmp(line, prefix, n) != 0) {
        return false;
    }
    *rest = line + n;
    return true;
}

// The argument ends at the '#', where there is one
static bool is(const char *arg, const char *word)
{
    size_t n = strcspn(arg, "#");
    return n == strlen(word) && strncmp(arg, word, n) == 0;
}

static board_hal_wake_t wake_from_reason(const char *arg)
{
    if (is(arg, "cron")) {
        return BOARD_HAL_WAKE_TIMER;
    }
    // Someone is at the frame: a key, the phone over BLE, or a charger just
    // plugged into a flat battery
    static const char *const attended[] = {"powerkey", "phone", "factory", "colorcycle",
                                           "lowbatt_recover"};
    for (size_t i = 0; i < sizeof(attended) / sizeof(attended[0]); i++) {
        if (is(arg, attended[i])) {
            return BOARD_HAL_WAKE_BUTTON;
        }
    }
    if (is(arg, "lowpower") || is(arg, "lowbatt")) {
        return BOARD_HAL_WAKE_LOW_BATTERY;
    }
    return BOARD_HAL_WAKE_POWER_ON;  // cold, reset, unknown
}

// Twelve hex digits, most significant byte first
static bool read_mac(const char *arg, char mac[18])
{
    if (strcspn(arg, "#") != 12 || strncmp(arg, "000000000000", 12) == 0) {
        return false;
    }
    char *out = mac;
    for (int i = 0; i < 12; i++) {
        if (!isxdigit((unsigned char) arg[i])) {
            return false;
        }
        if (i > 0 && i % 2 == 0) {
            *out++ = ':';
        }
        *out++ = (char) toupper((unsigned char) arg[i]);
    }
    *out = '\0';
    return true;
}

n32_msg_t n32_parse(const char *line)
{
    n32_msg_t msg = {.type = N32_OTHER, .wake = BOARD_HAL_WAKE_POWER_ON};
    const char *arg;

    if (after(line, "AT=GETBOOT,", &arg)) {
        msg.type = N32_BOOT;
        msg.ok = true;
        msg.wake = wake_from_reason(arg);
    } else if (after(line, "AT=GETCRON,", &arg)) {
        char *end;
        unsigned long left = strtoul(arg, &end, 10);
        if (end != arg && (*end == '#' || *end == '\0')) {
            msg.type = N32_ALARM_LEFT;
            msg.ok = true;
            msg.seconds = left;
        }
    } else if (after(line, "AT=SETCRON=", &arg)) {
        msg.type = N32_ALARM_SET;
        msg.ok = is(arg, "OK");
    } else if (after(line, "AT=POWEROFF=", &arg)) {
        msg.type = N32_POWER_OFF;
        msg.ok = is(arg, "OK");
    } else if (after(line, "AT=BTMAC", &arg)) {
        // ",<address>", or "=ERR,-1"
        msg.type = N32_BT_MAC;
        msg.ok = *arg == ',' && read_mac(arg + 1, msg.mac);
    } else if (after(line, "AT=SETNAME=", &arg)) {
        msg.type = N32_NAME_SET;
        msg.ok = is(arg, "OK");
    } else if (is(line, "AT=BATT?")) {
        msg.type = N32_BATTERY_QUERY;
    } else if (is(line, "AT=POWERSHORT")) {
        msg.type = N32_POWER_KEY;
    } else if (is(line, "AT=RESTORE")) {
        msg.type = N32_RESTORE;
    }
    return msg;
}

bool n32_line_push(n32_line_t *line, char c)
{
    if (c == '\n' || c == '\r') {
        bool complete = line->len > 0 && !line->overflow;
        line->text[line->len] = '\0';
        line->len = 0;
        line->overflow = false;
        return complete;
    }
    if (line->len + 1 < sizeof(line->text)) {
        line->text[line->len++] = c;
    } else {
        line->overflow = true;
    }
    return false;
}

bool eta9002_decode(const uint8_t regs[4], int *percent, int *millivolts)
{
    // Charge in 1/512 %, voltage in 1/8192 V
    uint32_t soc = (uint32_t) regs[0] << 8 | regs[1];
    uint32_t volts = (uint32_t) regs[2] << 8 | regs[3];
    if (volts == 0 || volts == 0xFFFF) {
        return false;
    }
    int pct = (int) ((soc + 256) / 512);
    *percent = pct > 100 ? 100 : pct;
    *millivolts = (int) ((volts * 1000 + 4096) >> 13);
    return true;
}

bool n32_battery_flat(int percent, bool external_power)
{
    return percent >= 0 && percent <= 5 && !external_power;
}

bool eta69631_setup(bool (*read)(uint8_t reg, uint8_t *value),
                    bool (*write)(uint8_t reg, uint8_t value))
{
    static const struct {
        uint8_t reg, mask, value;
    } settings[] = {
        {0x01, 0x40, 0x40},                       // restart the watchdog
        {0x05, 0x30, 0x00},                       // then turn it off: it resets the rest
        {0x04, 0xFC, ((4350 - 4070) / 10) << 2},  // full at 4.35 V: a high-voltage cell
        {0x0D, 0x80, 0x00},                       // no extra step on that voltage
        {0x02, 0xFF, 2000 / 20},                  // charge at 2 A
        {0x03, 0x0F, (100 - 20) / 20},            // done below 100 mA
        {0x01, 0x10, 0x10},                       // charging on
        {0x0A, 0x03, 0x03},                       // no interrupts for input limits
    };
    uint8_t part;
    if (!read(0x0B, &part) || (part & 0x7C) != 0x3C) {
        return false;
    }
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        uint8_t old;
        if (!read(settings[i].reg, &old)) {
            return false;
        }
        uint8_t value = (old & ~settings[i].mask) | settings[i].value;
        if (value != old && !write(settings[i].reg, value)) {
            return false;
        }
    }
    return true;
}

bool eta69631_power_good(uint8_t status)
{
    return status & 0x04;
}

bool eta69631_charging(uint8_t status)
{
    uint8_t phase = (status >> 3) & 0x03;
    return phase == 1 || phase == 2;  // pre-charge or fast charge; 3 is done
}
