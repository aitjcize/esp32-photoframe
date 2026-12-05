// Downloads album copies of a photo the server names by X-Image-Id are saved
// once: a repeat is shown but not saved again.

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

extern "C" {
#include "download_name.h"
}

namespace
{

std::string BaseName(const char *id, long long now)
{
    char out[96];
    download_album_base_name(id, now, out, sizeof(out));
    return out;
}

std::set<std::string> files;
std::vector<std::string> probed;

bool FakeExists(const char *path)
{
    probed.push_back(path);
    return files.count(path) > 0;
}

}  // namespace

TEST(DownloadName, AcceptsShortFilenameSafeIds)
{
    EXPECT_TRUE(download_image_id_is_valid("0123456789abcdef"));
    EXPECT_TRUE(download_image_id_is_valid("Photo_1-B"));
    EXPECT_TRUE(download_image_id_is_valid("x"));
    EXPECT_TRUE(download_image_id_is_valid(std::string(DOWNLOAD_IMAGE_ID_MAX_LEN, 'a').c_str()));
}

TEST(DownloadName, RefusesUnsafeOrOverlongIds)
{
    EXPECT_FALSE(download_image_id_is_valid(nullptr));
    EXPECT_FALSE(download_image_id_is_valid(""));
    EXPECT_FALSE(
        download_image_id_is_valid(std::string(DOWNLOAD_IMAGE_ID_MAX_LEN + 1, 'a').c_str()));
    for (const char *bad : {"../x", "a/b", "a\\b", ".hidden", "a.b", "a b", "a:b", "é", "a%2F"}) {
        EXPECT_FALSE(download_image_id_is_valid(bad)) << bad;
    }
}

TEST(DownloadName, AnUnusableHeaderClearsAnEarlierId)
{
    char id[DOWNLOAD_IMAGE_ID_MAX_LEN + 1];
    EXPECT_TRUE(download_image_id_take(id, "0123456789abcdef"));
    EXPECT_STREQ("0123456789abcdef", id);
    EXPECT_FALSE(download_image_id_take(id, "../evil"));
    EXPECT_STREQ("", id);
    EXPECT_TRUE(download_image_id_take(id, std::string(DOWNLOAD_IMAGE_ID_MAX_LEN, 'z').c_str()));
    EXPECT_EQ(std::string(DOWNLOAD_IMAGE_ID_MAX_LEN, 'z'), id);
}

TEST(DownloadName, NamesByIdOrElseByTime)
{
    EXPECT_EQ("download_id_0123456789abcdef", BaseName("0123456789abcdef", 1733390000));
    EXPECT_EQ("download_id_0123456789abcdef", BaseName("0123456789abcdef", 1733390999))
        << "the same photo gets the same name";
    EXPECT_NE(BaseName("1733390000", 0), BaseName(nullptr, 1733390000))
        << "a numeric id never lands on a time-based name";
    EXPECT_EQ("download_1733390000", BaseName(nullptr, 1733390000));
    EXPECT_EQ("download_1733390000", BaseName("", 1733390000));
    EXPECT_EQ("download_1733390000", BaseName("../../config", 1733390000));
}

TEST(DownloadName, BaseNameIsTruncatedNotOverrun)
{
    char out[12];
    download_album_base_name("0123456789abcdef", 0, out, sizeof(out));
    EXPECT_EQ(std::string("download_id"), out);
}

TEST(DownloadName, ARepeatInAnyFormatIsNotSavedAgain)
{
    for (const char *ext : {".epdgz", ".bmp", ".png"}) {
        files = {std::string("/s/Downloads/download_id_ab") + ext};
        EXPECT_TRUE(download_album_has_copy("/s/Downloads", "ab", FakeExists)) << ext;
    }
}

TEST(DownloadName, AFirstShowingIsSaved)
{
    // Only a preview, another photo, or a time-named copy: no copy of this one
    files = {"/s/Downloads/download_id_ab.jpg", "/s/Downloads/download_id_abc.epdgz",
             "/s/Downloads/download_1733390000.epdgz"};
    EXPECT_FALSE(download_album_has_copy("/s/Downloads", "ab", FakeExists));
}

TEST(DownloadName, WithoutAnIdEveryDownloadIsSaved)
{
    files = {"/s/Downloads/download_id_.epdgz"};
    probed.clear();
    EXPECT_FALSE(download_album_has_copy("/s/Downloads", nullptr, FakeExists));
    EXPECT_FALSE(download_album_has_copy("/s/Downloads", "", FakeExists));
    EXPECT_FALSE(download_album_has_copy("/s/Downloads", "../x", FakeExists));
    EXPECT_TRUE(probed.empty()) << "an unusable id never reaches the filesystem";
}
