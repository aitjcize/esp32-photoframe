// Tests for panel_hint_format.c: the panel image the web flasher writes
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

extern "C" {
#include "panel_hint.h"
}

namespace
{

// A 64-byte read of the partition: the image, the rest erased
std::vector<uint8_t> Image(const std::string &content)
{
    std::vector<uint8_t> buf(64, 0xFF);
    std::copy(content.begin(), content.end(), buf.begin());
    return buf;
}

}  // namespace

TEST(PanelHint, ReadsThePanelId)
{
    auto buf = Image(std::string("PFPANEL1") + "7in5_gray4" + '\0');
    char id[32];
    ASSERT_TRUE(panel_hint_parse(buf.data(), buf.size(), id, sizeof(id)));
    EXPECT_STREQ(id, "7in5_gray4");
}

TEST(PanelHint, AnErasedPartitionHoldsNone)
{
    std::vector<uint8_t> buf(64, 0xFF);
    char id[32];
    EXPECT_FALSE(panel_hint_parse(buf.data(), buf.size(), id, sizeof(id)));
}

TEST(PanelHint, AnythingElseIsRefused)
{
    char id[32];
    for (const std::string &content : {
             std::string("PFPANEL2") + "7in5_bw" + '\0',  // another format
             std::string("PFPANEL1") + '\0',              // no id
             std::string("PFPANEL1") + "7in5 bw" + '\0',  // not an id
             std::string("PFPANEL1") + "7IN5_BW" + '\0',
         }) {
        auto buf = Image(content);
        EXPECT_FALSE(panel_hint_parse(buf.data(), buf.size(), id, sizeof(id))) << content;
    }
}

TEST(PanelHint, AnIdTooLongOrUnterminatedIsRefused)
{
    char id[8];
    auto buf = Image(std::string("PFPANEL1") + "7in5_gray4" + '\0');
    EXPECT_FALSE(panel_hint_parse(buf.data(), buf.size(), id, sizeof(id)));

    std::vector<uint8_t> full(16, 'a');
    std::copy_n("PFPANEL1", 8, full.begin());
    char big[32];
    EXPECT_FALSE(panel_hint_parse(full.data(), full.size(), big, sizeof(big)));
}
