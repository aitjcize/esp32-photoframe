#include <gtest/gtest.h>

#include <string>

#include "bt_wake_info.h"

static std::string Info(bool enabled, bool on_connect, const char *mac, const char *name)
{
    cJSON *info = cJSON_CreateObject();
    bt_wake_info_add(info, enabled, on_connect, mac, name);
    char *text = cJSON_PrintUnformatted(info);
    std::string out = text;
    cJSON_free(text);
    cJSON_Delete(info);
    return out;
}

TEST(BtWakeInfo, TellsHowToReachABuiltInRadio)
{
    EXPECT_EQ(Info(true, false, "AA:BB:CC:DD:EE:FF", "Frame DAFC8"),
              R"({"bt_wake":{"mode":"pulse","mac":"AA:BB:CC:DD:EE:FF",)"
              R"("name":"Frame DAFC8"}})");
}

TEST(BtWakeInfo, TellsWhichModuleTheOwnerWired)
{
    EXPECT_EQ(Info(true, true, "AA:BB:CC:DD:EE:FF", nullptr),
              R"({"bt_wake":{"mode":"link","mac":"AA:BB:CC:DD:EE:FF"}})");
}

TEST(BtWakeInfo, AnUnreadAddressIsLeftOutButAMissingOneIsBlank)
{
    EXPECT_EQ(Info(true, false, nullptr, nullptr), R"({"bt_wake":{"mode":"pulse"}})");
    EXPECT_EQ(Info(true, false, "", nullptr), R"({"bt_wake":{"mode":"pulse","mac":""}})");
}

TEST(BtWakeInfo, NothingWhenTurnedOff)
{
    EXPECT_EQ(Info(false, true, "AA:BB:CC:DD:EE:FF", "x"), "{}");
}
