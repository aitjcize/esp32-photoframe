// The reset reason /api/system-info reports and the boot log prints.

#include <gtest/gtest.h>

#include <set>
#include <string>

extern "C" {
#include "reset_reason.h"
}

namespace
{

TEST(ResetReason, TheOnesThatMatter)
{
    EXPECT_STREQ(reset_reason_name(ESP_RST_POWERON), "poweron");
    EXPECT_STREQ(reset_reason_name(ESP_RST_DEEPSLEEP), "deepsleep");
    EXPECT_STREQ(reset_reason_name(ESP_RST_PANIC), "panic");
    EXPECT_STREQ(reset_reason_name(ESP_RST_TASK_WDT), "task_wdt");
    EXPECT_STREQ(reset_reason_name(ESP_RST_BROWNOUT), "brownout");
}

TEST(ResetReason, EveryReasonHasItsOwnName)
{
    std::set<std::string> names;
    for (int r = ESP_RST_POWERON; r <= ESP_RST_CPU_LOCKUP; r++) {
        std::string name = reset_reason_name((esp_reset_reason_t) r);
        EXPECT_NE(name, "unknown") << "reason " << r;
        EXPECT_TRUE(names.insert(name).second) << name << " named twice";
    }
}

TEST(ResetReason, OthersAreUnknown)
{
    EXPECT_STREQ(reset_reason_name(ESP_RST_UNKNOWN), "unknown");
    EXPECT_STREQ(reset_reason_name((esp_reset_reason_t) 99), "unknown");
}

}  // namespace
