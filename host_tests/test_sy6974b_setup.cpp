// The reTerminals' charge limits (sy6974b_setup.c)
#include <gtest/gtest.h>

#include <map>
#include <utility>
#include <vector>

extern "C" {
#include "sy6974b_setup.h"
}

namespace
{
struct FakeCharger {
    std::map<int, uint8_t> regs;
    std::vector<std::pair<int, int>> writes;
    int broken_read = -1;
    int broken_write = -1;
};

bool Read(void *ctx, uint8_t reg, uint8_t *value)
{
    auto *c = static_cast<FakeCharger *>(ctx);
    *value = c->regs[reg];
    return reg != c->broken_read;
}

bool Write(void *ctx, uint8_t reg, uint8_t value)
{
    auto *c = static_cast<FakeCharger *>(ctx);
    if (reg == c->broken_write) {
        return false;
    }
    c->regs[reg] = value;
    c->writes.push_back({reg, value});
    return true;
}

using Writes = std::vector<std::pair<int, int>>;

bool SetUpCharger(FakeCharger &c, int *old_ma = nullptr)
{
    sy6974b_setup_ops_t ops = {&c, Read, Write};
    return sy6974b_setup(&ops, old_ma);
}
}  // namespace

TEST(Sy6974bSetup, TurnsTheWatchdogOffFirstThenSetsTheLimits)
{
    FakeCharger c;
    c.regs = {{0x00, 0x17}, {0x02, 0x22}, {0x05, 0x1F}, {0x06, 0x06}};
    int old_ma = 0;
    ASSERT_TRUE(SetUpCharger(c, &old_ma));
    EXPECT_EQ(old_ma, 2040);
    EXPECT_EQ(c.writes, (Writes{{0x05, 0x0F}, {0x06, 0x02}, {0x00, 0x09}, {0x02, 0x08}}));
}

TEST(Sy6974bSetup, KeepsTheOtherBits)
{
    FakeCharger c;
    c.regs = {{0x00, 0xFF}, {0x02, 0xFF}, {0x05, 0xFF}, {0x06, 0xFF}};
    ASSERT_TRUE(SetUpCharger(c));
    EXPECT_EQ(c.writes, (Writes{{0x05, 0xCF}, {0x06, 0xF2}, {0x00, 0xE9}, {0x02, 0xC8}}));
}

TEST(Sy6974bSetup, WritesNothingOnTheNextWake)
{
    FakeCharger c;
    ASSERT_TRUE(SetUpCharger(c));
    c.writes.clear();
    int old_ma = 0;
    ASSERT_TRUE(SetUpCharger(c, &old_ma));
    EXPECT_EQ(old_ma, 480);
    EXPECT_TRUE(c.writes.empty());
}

TEST(Sy6974bSetup, StopsWhenTheWatchdogStaysOn)
{
    for (bool read : {true, false}) {
        FakeCharger c;
        c.regs[0x05] = 0x1F;
        (read ? c.broken_read : c.broken_write) = 0x05;
        int old_ma = 0;
        EXPECT_FALSE(SetUpCharger(c, &old_ma));
        EXPECT_EQ(old_ma, -1);
        EXPECT_TRUE(c.writes.empty());
    }
}
