// The heap line logged around fetches and display updates: internal RAM and
// PSRAM apart, so internal RAM running out shows.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

extern "C" {
#include "heap_report.h"
}

namespace
{

std::string format(heap_region_t internal, heap_region_t psram, size_t len = HEAP_REPORT_LINE_MAX)
{
    char line[HEAP_REPORT_LINE_MAX];
    memset(line, 'x', sizeof(line));
    heap_report_format(&internal, &psram, line, len);
    return line;
}

TEST(HeapReport, BothRegions)
{
    EXPECT_EQ(format({41236, 30720, 18044}, {7340032, 7208960, 6291456}),
              "internal 41236 free, 30720 largest, 18044 min; "
              "psram 7340032 free, 7208960 largest, 6291456 min");
}

TEST(HeapReport, NoPsramLeavesItOut)
{
    EXPECT_EQ(format({41236, 30720, 18044}, {0, 0, 0}),
              "internal 41236 free, 30720 largest, 18044 min");
}

TEST(HeapReport, PsramUsedUpIsStillShown)
{
    EXPECT_EQ(format({1000, 500, 200}, {0, 0, 4096}),
              "internal 1000 free, 500 largest, 200 min; psram 0 free, 0 largest, 4096 min");
}

TEST(HeapReport, LargestValuesFit)
{
    const size_t big = SIZE_MAX;
    std::string line = format({big, big, big}, {big, big, big});
    EXPECT_NE(line.find("; psram "), std::string::npos);
    EXPECT_LT(line.size(), (size_t) HEAP_REPORT_LINE_MAX);
}

TEST(HeapReport, ShortBufferIsTruncatedAndTerminated)
{
    char line[16];
    heap_region_t internal = {41236, 30720, 18044};
    heap_region_t psram = {7340032, 7208960, 6291456};
    heap_report_format(&internal, &psram, line, sizeof(line));
    EXPECT_STREQ(line, "internal 41236 ");
}

}  // namespace
