#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

extern "C" {
#include "gt911_sleep.h"
}

namespace
{

// Records the bus traffic as one string per step.
struct FakeBus {
    std::set<uint8_t> present;
    bool write_fails = false;
    std::vector<std::string> log;
};

void set_int_low(void *ctx)
{
    static_cast<FakeBus *>(ctx)->log.push_back("int_low");
}

int probe(void *ctx, uint8_t addr)
{
    auto *bus = static_cast<FakeBus *>(ctx);
    char buf[16];
    snprintf(buf, sizeof(buf), "probe %02X", addr);
    bus->log.push_back(buf);
    return bus->present.count(addr) ? 0 : -1;
}

int write(void *ctx, uint8_t addr, const uint8_t *data, size_t len)
{
    auto *bus = static_cast<FakeBus *>(ctx);
    std::string s;
    char buf[16];
    snprintf(buf, sizeof(buf), "write %02X:", addr);
    s = buf;
    for (size_t i = 0; i < len; i++) {
        snprintf(buf, sizeof(buf), " %02X", data[i]);
        s += buf;
    }
    bus->log.push_back(s);
    return bus->write_fails ? -1 : 0;
}

uint8_t run(FakeBus &bus)
{
    gt911_sleep_ops_t ops = {&bus, set_int_low, probe, write};
    return gt911_sleep_sequence(&ops);
}

}  // namespace

TEST(Gt911Sleep, DrivesIntLowThenSendsScreenOffToPrimaryAddress)
{
    FakeBus bus;
    bus.present = {0x5D};
    EXPECT_EQ(run(bus), 0x5D);
    EXPECT_EQ(bus.log, (std::vector<std::string>{"int_low", "probe 5D", "write 5D: 80 40 05"}));
}

TEST(Gt911Sleep, FallsBackToSecondaryAddress)
{
    FakeBus bus;
    bus.present = {0x14};
    EXPECT_EQ(run(bus), 0x14);
    EXPECT_EQ(bus.log,
              (std::vector<std::string>{"int_low", "probe 5D", "probe 14", "write 14: 80 40 05"}));
}

TEST(Gt911Sleep, NoControllerStillLeavesIntLow)
{
    FakeBus bus;
    EXPECT_EQ(run(bus), 0);
    EXPECT_EQ(bus.log, (std::vector<std::string>{"int_low", "probe 5D", "probe 14"}));
}

TEST(Gt911Sleep, FailedWriteReportsNotSlept)
{
    FakeBus bus;
    bus.present = {0x5D};
    bus.write_fails = true;
    EXPECT_EQ(run(bus), 0);
}
