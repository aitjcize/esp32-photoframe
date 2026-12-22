#include <gtest/gtest.h>

#include <string>

#include "bt_wake_info.h"

static std::string Info(bool enabled, const char *mac)
{
    cJSON *info = cJSON_CreateObject();
    bt_wake_info_add(info, enabled, mac);
    char *text = cJSON_PrintUnformatted(info);
    std::string out = text;
    cJSON_free(text);
    cJSON_Delete(info);
    return out;
}

TEST(BtWakeInfo, TellsHowToReachTheModule)
{
    EXPECT_EQ(Info(true, "AA:BB:CC:DD:EE:FF"),
              R"({"bt_wake":{"mode":"pulse","mac":"AA:BB:CC:DD:EE:FF"}})");
}

TEST(BtWakeInfo, AMissingAddressIsBlank)
{
    EXPECT_EQ(Info(true, ""), R"({"bt_wake":{"mode":"pulse","mac":""}})");
}

TEST(BtWakeInfo, NothingWhenTurnedOff)
{
    EXPECT_EQ(Info(false, "AA:BB:CC:DD:EE:FF"), "{}");
}
