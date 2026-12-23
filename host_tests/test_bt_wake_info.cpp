#include <gtest/gtest.h>

#include <string>

#include "bt_wake_info.h"

static std::string Info(bool enabled, bool on_connect, const char *mac)
{
    cJSON *info = cJSON_CreateObject();
    bt_wake_info_add(info, enabled, on_connect, mac);
    char *text = cJSON_PrintUnformatted(info);
    std::string out = text;
    cJSON_free(text);
    cJSON_Delete(info);
    return out;
}

TEST(BtWakeInfo, TellsWhichModuleTheOwnerWired)
{
    EXPECT_EQ(Info(true, false, "AA:BB:CC:DD:EE:FF"),
              R"({"bt_wake":{"mode":"pulse","mac":"AA:BB:CC:DD:EE:FF"}})");
    EXPECT_EQ(Info(true, true, "AA:BB:CC:DD:EE:FF"),
              R"({"bt_wake":{"mode":"link","mac":"AA:BB:CC:DD:EE:FF"}})");
}

TEST(BtWakeInfo, AMissingAddressIsBlank)
{
    EXPECT_EQ(Info(true, false, ""), R"({"bt_wake":{"mode":"pulse","mac":""}})");
}

TEST(BtWakeInfo, NothingWhenTurnedOff)
{
    EXPECT_EQ(Info(false, true, "AA:BB:CC:DD:EE:FF"), "{}");
}
