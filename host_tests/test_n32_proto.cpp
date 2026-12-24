// The Bloomin8 Gen 2 companion protocol: N32 lines, and the gauge and
// charger registers
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "../components/board_hal/src/n32_proto.h"

namespace
{
std::vector<std::string> lines(const std::string &bytes)
{
    n32_line_t line = {};
    std::vector<std::string> out;
    for (char c : bytes) {
        if (n32_line_push(&line, c)) {
            out.push_back(line.text);
        }
    }
    return out;
}
}  // namespace

TEST(N32Proto, MapsEveryBootReason)
{
    const std::vector<std::pair<const char *, board_hal_wake_t>> reasons = {
        {"cold", BOARD_HAL_WAKE_POWER_ON},          {"reset", BOARD_HAL_WAKE_POWER_ON},
        {"unknown", BOARD_HAL_WAKE_POWER_ON},       {"cron", BOARD_HAL_WAKE_TIMER},
        {"powerkey", BOARD_HAL_WAKE_BUTTON},        {"phone", BOARD_HAL_WAKE_BUTTON},
        {"factory", BOARD_HAL_WAKE_BUTTON},         {"colorcycle", BOARD_HAL_WAKE_BUTTON},
        {"lowbatt_recover", BOARD_HAL_WAKE_BUTTON}, {"lowbatt", BOARD_HAL_WAKE_LOW_BATTERY},
        {"lowpower", BOARD_HAL_WAKE_LOW_BATTERY},   {"cronies", BOARD_HAL_WAKE_POWER_ON},
    };
    for (const auto &[reason, wake] : reasons) {
        n32_msg_t msg = n32_parse((std::string("AT=GETBOOT,") + reason + "#").c_str());
        EXPECT_EQ(msg.type, N32_BOOT) << reason;
        EXPECT_TRUE(msg.ok);
        EXPECT_EQ(msg.wake, wake) << reason;
    }
}

TEST(N32Proto, ReadsRepliesWithAndWithoutTheHash)
{
    for (const char *line : {"AT=SETCRON=OK", "AT=SETCRON=OK#"}) {
        n32_msg_t msg = n32_parse(line);
        EXPECT_EQ(msg.type, N32_ALARM_SET);
        EXPECT_TRUE(msg.ok);
    }
    EXPECT_EQ(n32_parse("AT=SETCRON=ERR,-2#").type, N32_ALARM_SET);
    EXPECT_FALSE(n32_parse("AT=SETCRON=ERR,-2#").ok);
    EXPECT_EQ(n32_parse("AT=POWEROFF=OK").type, N32_POWER_OFF);
    EXPECT_TRUE(n32_parse("AT=POWEROFF=OK").ok);
    EXPECT_EQ(n32_parse("AT=GETCRON,3600#").type, N32_ALARM_LEFT);
    EXPECT_EQ(n32_parse("AT=GETCRON,3600#").seconds, 3600u);
    EXPECT_EQ(n32_parse("AT=GETCRON,0#").type, N32_ALARM_LEFT);
    EXPECT_EQ(n32_parse("AT=GETCRON,#").type, N32_OTHER);
    EXPECT_EQ(n32_parse("AT=GETCRON,12x#").type, N32_OTHER);
}

TEST(N32Proto, ReadsTheRadioAddress)
{
    n32_msg_t msg = n32_parse("AT=BTMAC,c4a1B2030405#");
    EXPECT_EQ(msg.type, N32_BT_MAC);
    ASSERT_TRUE(msg.ok);
    EXPECT_STREQ(msg.mac, "C4:A1:B2:03:04:05");
    for (const char *line :
         {"AT=BTMAC=ERR,-1#", "AT=BTMAC,#", "AT=BTMAC,C4A1B20304#", "AT=BTMAC,C4A1B2030405FF#",
          "AT=BTMAC,C4A1B203040G#", "AT=BTMAC,000000000000#", "AT=BTMAC"}) {
        // Still the answer, so the request does not wait for its timeout
        EXPECT_EQ(n32_parse(line).type, N32_BT_MAC) << line;
        EXPECT_FALSE(n32_parse(line).ok) << line;
    }
}

TEST(N32Proto, ReadsTheNameAnswer)
{
    EXPECT_EQ(n32_parse("AT=SETNAME=OK").type, N32_NAME_SET);
    EXPECT_TRUE(n32_parse("AT=SETNAME=OK").ok);
    EXPECT_EQ(n32_parse("AT=SETNAME=ERR,-3#").type, N32_NAME_SET);
    EXPECT_FALSE(n32_parse("AT=SETNAME=ERR,-3#").ok);
}

TEST(N32Proto, TellsTheKeyEventsApart)
{
    EXPECT_EQ(n32_parse("AT=BATT?#").type, N32_BATTERY_QUERY);
    EXPECT_EQ(n32_parse("AT=POWERSHORT#").type, N32_POWER_KEY);
    EXPECT_EQ(n32_parse("AT=RESTORE#").type, N32_RESTORE);
    // The first of the two holds, and giving up on them, change nothing
    for (const char *line : {"AT=RESTORECONFIRM#", "AT=RESTORECANCEL#", "AT=POWERKEY#",
                             "AT=CRON_FIRED#", "AT=KEYCLICK,1,sleep_wake#", "AT=READY#", ""}) {
        EXPECT_EQ(n32_parse(line).type, N32_OTHER) << line;
    }
}

TEST(N32Proto, SplitsLinesAndDropsOverlongOnes)
{
    EXPECT_EQ(lines("AT=BATT?#\r\n\nAT=SETCRON=OK\nAT=PART"),
              (std::vector<std::string>{"AT=BATT?#", "AT=SETCRON=OK"}));
    EXPECT_EQ(lines(std::string(500, 'x') + "\nAT=BATT?#\n"),
              (std::vector<std::string>{"AT=BATT?#"}));
}

TEST(Eta9002, DecodesChargeAndVoltage)
{
    int percent = -1, mv = -1;
    // 66 %, 3.9 V
    const uint8_t regs[4] = {0x84, 0x00, 0x7C, 0xCD};
    ASSERT_TRUE(eta9002_decode(regs, &percent, &mv));
    EXPECT_EQ(percent, 66);
    EXPECT_EQ(mv, 3900);
    const uint8_t over[4] = {0xFF, 0xFF, 0x86, 0x66};
    ASSERT_TRUE(eta9002_decode(over, &percent, &mv));
    EXPECT_EQ(percent, 100);
    EXPECT_EQ(mv, 4200);
}

TEST(Eta9002, HasNoReadingWhileStartingUp)
{
    int percent, mv;
    const uint8_t zero[4] = {}, ones[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    EXPECT_FALSE(eta9002_decode(zero, &percent, &mv));
    EXPECT_FALSE(eta9002_decode(ones, &percent, &mv));
}

TEST(Eta69631, SeparatesChargingFromPowered)
{
    EXPECT_FALSE(eta69631_power_good(0x00));
    EXPECT_FALSE(eta69631_charging(0x00));
    EXPECT_TRUE(eta69631_charging(0x0C));
    EXPECT_TRUE(eta69631_charging(0x14));
    // Charge done: still on external power
    EXPECT_TRUE(eta69631_power_good(0x1C));
    EXPECT_FALSE(eta69631_charging(0x1C));
}
