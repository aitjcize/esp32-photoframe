// Tests for display_type.c: what each panel color model shows
#include <gtest/gtest.h>

extern "C" {
#include "display_type.h"
}

TEST(DisplayType, GrayLevels)
{
    EXPECT_EQ(display_type_gray_levels("gc16"), 16);
    EXPECT_EQ(display_type_gray_levels("gc4"), 4);
    EXPECT_EQ(display_type_gray_levels("bw"), 2);
    EXPECT_EQ(display_type_gray_levels("spectra6"), 0);
    EXPECT_EQ(display_type_gray_levels(""), 0);
    EXPECT_EQ(display_type_gray_levels(nullptr), 0);
}

TEST(DisplayType, GrayPanelsHoldIntensities)
{
    EXPECT_TRUE(display_type_is_gray("gc16"));
    EXPECT_TRUE(display_type_is_gray("gc4"));
    EXPECT_TRUE(display_type_is_gray("bw"));
    EXPECT_FALSE(display_type_is_gray("spectra6"));
    // "gc" alone is no panel: the old prefix check took it for one
    EXPECT_FALSE(display_type_is_gray("gc"));
}

TEST(DisplayType, OnlySpectraHasBlueAndGreen)
{
    EXPECT_TRUE(display_type_has_blue_green("spectra6"));
    EXPECT_FALSE(display_type_has_blue_green("bwry"));
    EXPECT_FALSE(display_type_is_gray("bwry"));
    EXPECT_EQ(display_type_gray_step("bwry"), 1);
    EXPECT_FALSE(display_type_has_blue_green("bw"));
}

TEST(DisplayType, GrayStepReachesWhiteFromBlack)
{
    EXPECT_EQ(display_type_gray_step("gc16"), 1);
    EXPECT_EQ(display_type_gray_step("gc4"), 5);
    EXPECT_EQ(display_type_gray_step("bw"), 15);
    EXPECT_EQ(display_type_gray_step("spectra6"), 1);
}

// A splash made for a color panel, shown on a grayscale one the owner picked
TEST(DisplayType, InksTurnIntoTheirGrays)
{
    EXPECT_EQ(display_type_ink_to_gray(0), 0);   // black
    EXPECT_EQ(display_type_ink_to_gray(1), 15);  // white
    EXPECT_EQ(display_type_ink_to_gray(2), 14);  // yellow
    EXPECT_EQ(display_type_ink_to_gray(3), 3);   // red
    EXPECT_EQ(display_type_ink_to_gray(5), 1);   // blue
    EXPECT_EQ(display_type_ink_to_gray(6), 11);  // green
    EXPECT_EQ(display_type_ink_to_gray(9), 15);  // no ink: white
}

TEST(DisplayType, AFrameBufferOfInksTurnsIntoGraysInPlace)
{
    uint8_t buf[] = {0x01, 0x10, 0x23, 0x56};
    display_type_inks_to_grays(buf, sizeof(buf));
    EXPECT_EQ(buf[0], 0x0F);
    EXPECT_EQ(buf[1], 0xF0);
    EXPECT_EQ(buf[2], 0xE3);
    EXPECT_EQ(buf[3], 0x1B);
}

// An EE04 switched from its 7.3" color panel to a 7.5" one shows the photos
// stored for the color panel
TEST(DisplayType, AnInkPictureOnAGrayPanelTurnsGray)
{
    for (const char *type : {"gc4", "bw"}) {
        uint8_t buf[] = {0x01, 0x23, 0x56};
        EXPECT_TRUE(display_type_adapt_stored(buf, sizeof(buf), type)) << type;
        EXPECT_EQ(buf[0], 0x0F);
        EXPECT_EQ(buf[1], 0xE3);
        EXPECT_EQ(buf[2], 0x1B);
    }
}

TEST(DisplayType, AGrayPictureOnAGrayPanelIsLeftAlone)
{
    uint8_t bw[] = {0x0F, 0xF0, 0x00};
    EXPECT_FALSE(display_type_adapt_stored(bw, sizeof(bw), "bw"));
    EXPECT_EQ(bw[0], 0x0F);
    uint8_t gray4[] = {0x05, 0xAF};
    EXPECT_FALSE(display_type_adapt_stored(gray4, sizeof(gray4), "gc4"));
    EXPECT_EQ(gray4[0], 0x05);
    // black and "5" alone could be either: left alone
    uint8_t dark[] = {0x05, 0x50};
    EXPECT_FALSE(display_type_adapt_stored(dark, sizeof(dark), "gc4"));
    EXPECT_EQ(dark[0], 0x05);
}

TEST(DisplayType, AGrayPictureOnAColorPanelTurnsBlackAndWhite)
{
    uint8_t buf[] = {0x0F, 0x5A, 0xF0};
    EXPECT_TRUE(display_type_adapt_stored(buf, sizeof(buf), "spectra6"));
    EXPECT_EQ(buf[0], 0x01);
    EXPECT_EQ(buf[1], 0x01);
    EXPECT_EQ(buf[2], 0x10);
}

TEST(DisplayType, AnInkPictureOnAColorPanelIsLeftAlone)
{
    uint8_t buf[] = {0x01, 0x23, 0x56};
    EXPECT_FALSE(display_type_adapt_stored(buf, sizeof(buf), "spectra6"));
    EXPECT_EQ(buf[1], 0x23);
}

TEST(DisplayType, SixteenGrayPicturesAreNeverTouched)
{
    uint8_t buf[] = {0x12, 0x36};
    EXPECT_FALSE(display_type_adapt_stored(buf, sizeof(buf), "gc16"));
    EXPECT_EQ(buf[0], 0x12);
}
