// Album names become a directory under IMAGE_DIRECTORY; one that could reach
// another directory let deleting an album empty the SD card's root.

#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "album_name.h"
}

TEST(AlbumName, AcceptsOrdinaryNames)
{
    EXPECT_TRUE(album_name_is_valid("Default"));
    EXPECT_TRUE(album_name_is_valid("Summer 2026"));
    EXPECT_TRUE(album_name_is_valid("Kids+Pets"));
    EXPECT_TRUE(album_name_is_valid("a.b"));
    EXPECT_FALSE(album_name_is_valid("a..b"));  // the image routes refuse any ".."
    EXPECT_TRUE(album_name_is_valid("旅行"));
}

TEST(AlbumName, RefusesNamesThatLeaveTheImagesFolder)
{
    EXPECT_FALSE(album_name_is_valid(".."));
    EXPECT_FALSE(album_name_is_valid("."));
    EXPECT_FALSE(album_name_is_valid("../config"));
    EXPECT_FALSE(album_name_is_valid("a/b"));
    EXPECT_FALSE(album_name_is_valid("..\\config"));
    EXPECT_FALSE(album_name_is_valid("/storage"));
}

TEST(AlbumName, RefusesEmptyHiddenAndOverlongNames)
{
    EXPECT_FALSE(album_name_is_valid(nullptr));
    EXPECT_FALSE(album_name_is_valid(""));
    EXPECT_FALSE(album_name_is_valid(".hidden"));
    EXPECT_TRUE(album_name_is_valid(std::string(ALBUM_NAME_MAX_LEN, 'a').c_str()));
    EXPECT_FALSE(album_name_is_valid(std::string(ALBUM_NAME_MAX_LEN + 1, 'a').c_str()));
}
