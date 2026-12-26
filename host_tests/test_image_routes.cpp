// File and listing logic of the album image routes (image_routes.c), run
// against real directories: which file /api/image serves and as what, which
// thumbnail a delete removes, the body check of display and delete, moving
// an image between albums, and the single-pass album listing with its case
// rule for FAT.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include "cJSON.h"
#include "image_routes.h"
}

namespace
{

class ImageRoutesTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        std::string tmpl = ::testing::TempDir() + "image_routes_XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        dir_ = buf.data();
        ASSERT_EQ(mkdir((dir_ + "/Album").c_str(), 0755), 0);
    }

    void TearDown() override
    {
        std::string cmd = "rm -rf '" + dir_ + "'";
        system(cmd.c_str());
    }

    void Touch(const std::string &rel, const std::string &content = "x")
    {
        std::ofstream(dir_ + "/" + rel) << content;
    }

    // What /api/image would send: body and content type, or "" when 404
    std::pair<std::string, std::string> Serve(const char *rel)
    {
        const char *type = nullptr;
        FILE *fp = image_routes_open(dir_.c_str(), rel, &type);
        if (!fp) {
            return {"", ""};
        }
        std::string body;
        char buf[64];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
            body.append(buf, n);
        }
        fclose(fp);
        return {body, type};
    }

    // filename -> thumbnail ("" for none) of the album listing
    std::map<std::string, std::string> List(bool ignore_case)
    {
        image_listing_status_t status;
        cJSON *list =
            image_routes_album_listing((dir_ + "/Album").c_str(), "Album", ignore_case, &status);
        EXPECT_NE(list, nullptr);
        EXPECT_EQ(status, IMAGE_LISTING_OK);
        std::map<std::string, std::string> out;
        cJSON *item;
        cJSON_ArrayForEach(item, list)
        {
            EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(item, "album")), "Album");
            const char *thumb = cJSON_GetStringValue(cJSON_GetObjectItem(item, "thumbnail"));
            out[cJSON_GetStringValue(cJSON_GetObjectItem(item, "filename"))] = thumb ? thumb : "";
        }
        cJSON_Delete(list);
        return out;
    }

    std::string dir_;
};

TEST_F(ImageRoutesTest, ServesWithTheContentTypeOfTheExtension)
{
    Touch("Album/a.png", "png");
    Touch("Album/b.BMP", "bmp");
    Touch("Album/c.jpg", "jpg");
    Touch("Album/d.epdgz", "epd");
    EXPECT_EQ(Serve("Album/a.png"), std::make_pair(std::string("png"), std::string("image/png")));
    EXPECT_EQ(Serve("Album/b.BMP"), std::make_pair(std::string("bmp"), std::string("image/bmp")));
    EXPECT_EQ(Serve("Album/c.jpg"), std::make_pair(std::string("jpg"), std::string("image/jpeg")));
    // Anything else is sent as JPEG
    EXPECT_EQ(Serve("Album/d.epdgz").second, "image/jpeg");
}

// A missing .jpg thumbnail falls back to the image itself
TEST_F(ImageRoutesTest, MissingThumbnailFallsBackToPngThenBmp)
{
    Touch("Album/p.png", "the png");
    EXPECT_EQ(Serve("Album/p.jpg"),
              std::make_pair(std::string("the png"), std::string("image/png")));

    Touch("Album/b.bmp", "the bmp");
    EXPECT_EQ(Serve("Album/b.jpg"),
              std::make_pair(std::string("the bmp"), std::string("image/bmp")));

    Touch("Album/both.png", "png first");
    Touch("Album/both.bmp", "bmp second");
    EXPECT_EQ(Serve("Album/both.jpg").first, "png first");

    // Only a .jpg request falls back
    EXPECT_EQ(Serve("Album/p.bmp").first, "");
    EXPECT_EQ(Serve("Album/nothing.jpg").first, "");
    EXPECT_EQ(Serve("Album/p").first, "");
}

TEST_F(ImageRoutesTest, ThumbnailNameReplacesImageExtensions)
{
    struct Case {
        const char *image;
        const char *thumb;
    } cases[] = {
        {"Album/a.png", "Album/a.jpg"},
        {"Album/a.BMP", "Album/a.jpg"},
        {"Album/a.epdgz", "Album/a.jpg"},
        {"Album/a.b.png", "Album/a.b.jpg"},
        // Other names are left as they are: deleting one removes no thumbnail
        {"Album/a.jpg", "Album/a.jpg"},
        {"Album/a.gif", "Album/a.gif"},
        {"Album/noext", "Album/noext"},
    };
    for (const Case &c : cases) {
        char out[256];
        image_routes_thumbnail_name(c.image, out, sizeof(out));
        EXPECT_STREQ(out, c.thumb) << c.image;
    }
    char tiny[8];
    image_routes_thumbnail_name("Album/long.png", tiny, sizeof(tiny));
    EXPECT_STREQ(tiny, "Album/l");
}

TEST_F(ImageRoutesTest, RequestFilepathMustBeASafeString)
{
    struct Case {
        const char *body;
        const char *filepath;
        const char *error;
    } cases[] = {
        {R"({"filepath":"Album/a.png"})", "Album/a.png", nullptr},
        {R"({"path":"Album/a.png"})", nullptr, "Missing filepath"},
        {R"({"filepath":5})", nullptr, "Missing filepath"},
        {R"({"filepath":"../../etc/passwd"})", nullptr, "Invalid filepath"},
        {R"({"filepath":"/storage/x"})", nullptr, "Invalid filepath"},
    };
    for (const Case &c : cases) {
        cJSON *root = cJSON_Parse(c.body);
        const char *error = nullptr;
        const char *path = image_routes_request_filepath(root, &error);
        if (c.filepath) {
            EXPECT_STREQ(path, c.filepath) << c.body;
        } else {
            EXPECT_EQ(path, nullptr) << c.body;
            EXPECT_STREQ(error, c.error) << c.body;
        }
        cJSON_Delete(root);
    }
}

TEST_F(ImageRoutesTest, ListingPairsImagesWithTheirThumbnails)
{
    Touch("Album/a.png");
    Touch("Album/a.jpg");
    Touch("Album/b.bmp");
    Touch("Album/c.epdgz");
    Touch("Album/c.jpg");
    Touch("Album/orphan.jpg");  // a thumbnail without an image is not listed
    Touch("Album/notes.txt");
    Touch("Album/README");
    Touch("Album/._a.png");                                        // macOS resource fork
    ASSERT_EQ(mkdir((dir_ + "/Album/sub.png").c_str(), 0755), 0);  // a directory
    std::map<std::string, std::string> expected = {
        {"a.png", "a.jpg"}, {"b.bmp", ""}, {"c.epdgz", "c.jpg"}};
    EXPECT_EQ(List(false), expected);
}

// FAT on the SD card matches names regardless of case; LittleFS and memfs
// keep Photo.png and photo.png apart, each with its own thumbnail
TEST_F(ImageRoutesTest, ThumbnailCaseFollowsTheFilesystem)
{
    Touch("Album/Photo.PNG");
    Touch("Album/photo.jpg");
    EXPECT_EQ(List(true)["Photo.PNG"], "photo.jpg");
    EXPECT_EQ(List(false)["Photo.PNG"], "");
}

TEST_F(ImageRoutesTest, EmptyAndMissingAlbums)
{
    EXPECT_TRUE(List(false).empty());
    image_listing_status_t status;
    EXPECT_EQ(image_routes_album_listing((dir_ + "/Missing").c_str(), "Missing", false, &status),
              nullptr);
    EXPECT_EQ(status, IMAGE_LISTING_NO_DIRECTORY);
}

TEST_F(ImageRoutesTest, LargeAlbumIsListedInOnePass)
{
    for (int i = 0; i < 300; i++) {
        Touch("Album/img" + std::to_string(i) + ".png");
        if (i % 2 == 0) {
            Touch("Album/img" + std::to_string(i) + ".jpg");
        }
    }
    std::map<std::string, std::string> listed = List(false);
    ASSERT_EQ(listed.size(), 300u);
    EXPECT_EQ(listed["img10.png"], "img10.jpg");
    EXPECT_EQ(listed["img11.png"], "");
}

bool Exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

std::string Read(const std::string &path)
{
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

TEST_F(ImageRoutesTest, MoveTakesTheThumbnailAlong)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/a.png", "image");
    Touch("Album/a.jpg", "thumb");
    Touch("Trip/a.jpg", "stray");  // a thumbnail without its image
    char dest[256];
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/a.png", "Trip", false, dest, sizeof(dest)),
              IMAGE_MOVE_OK);
    EXPECT_STREQ(dest, "Trip/a.png");
    EXPECT_FALSE(Exists(dir_ + "/Album/a.png"));
    EXPECT_FALSE(Exists(dir_ + "/Album/a.jpg"));
    EXPECT_EQ(Read(dir_ + "/Trip/a.png"), "image");
    EXPECT_EQ(Read(dir_ + "/Trip/a.jpg"), "thumb");
}

TEST_F(ImageRoutesTest, MoveWithoutAThumbnail)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/b.epdgz");
    char dest[256];
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/b.epdgz", "Trip", false, dest, sizeof(dest)),
              IMAGE_MOVE_OK);
    EXPECT_TRUE(Exists(dir_ + "/Trip/b.epdgz"));
    EXPECT_FALSE(Exists(dir_ + "/Trip/b.jpg"));
}

TEST_F(ImageRoutesTest, MoveRefusals)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/a.png", "mine");
    Touch("Album/a.jpg");
    Touch("Album/thumb.jpg");
    Touch("Trip/taken.png", "theirs");
    Touch("Album/taken.png");
    Touch("loose.png");
    // Another format of the same name would take over its thumbnail
    Touch("Album/d.png");
    Touch("Album/d.jpg", "mine");
    Touch("Trip/d.epdgz");
    Touch("Trip/d.jpg", "theirs");
    Touch("Album/e.png");
    Touch("Trip/e.PNG");
    struct Case {
        const char *relpath;
        const char *album;
        image_move_status_t status;
    } cases[] = {
        {"Album/thumb.jpg", "Trip", IMAGE_MOVE_NOT_IMAGE},
        {"loose.png", "Trip", IMAGE_MOVE_NOT_IMAGE},
        {"Album/sub/a.png", "Trip", IMAGE_MOVE_NOT_IMAGE},
        {"/Album/a.png", "Trip", IMAGE_MOVE_NOT_IMAGE},
        {"../Album/a.png", "Trip", IMAGE_MOVE_NOT_IMAGE},
        {"Album/a.png", "..", IMAGE_MOVE_BAD_ALBUM},
        {"Album/a.png", "a/b", IMAGE_MOVE_BAD_ALBUM},
        {"Album/a.png", "", IMAGE_MOVE_BAD_ALBUM},
        {"Album/gone.png", "Trip", IMAGE_MOVE_NO_IMAGE},
        {"Album/a.png", "Missing", IMAGE_MOVE_NO_ALBUM},
        {"Album/a.png", "Album", IMAGE_MOVE_SAME_ALBUM},
        {"Album/taken.png", "Trip", IMAGE_MOVE_EXISTS},
        {"Album/d.png", "Trip", IMAGE_MOVE_EXISTS},
        {"Album/e.png", "Trip", IMAGE_MOVE_EXISTS},
    };
    for (const Case &c : cases) {
        char dest[256];
        EXPECT_EQ(image_routes_move(dir_.c_str(), c.relpath, c.album, false, dest, sizeof(dest)),
                  c.status)
            << c.relpath << " -> " << c.album;
    }
    // Nothing moved or overwritten
    EXPECT_EQ(Read(dir_ + "/Album/a.png"), "mine");
    EXPECT_TRUE(Exists(dir_ + "/Album/a.jpg"));
    EXPECT_EQ(Read(dir_ + "/Trip/taken.png"), "theirs");
    EXPECT_EQ(Read(dir_ + "/Trip/d.jpg"), "theirs");
    EXPECT_EQ(Read(dir_ + "/Album/d.jpg"), "mine");
}

TEST_F(ImageRoutesTest, MoveRemovesAStrayThumbnailWithoutOneOfItsOwn)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/b.epdgz");
    Touch("Trip/b.jpg", "stray");
    char dest[256];
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/b.epdgz", "Trip", false, dest, sizeof(dest)),
              IMAGE_MOVE_OK);
    EXPECT_FALSE(Exists(dir_ + "/Trip/b.jpg"));
}

// photo.png and photo.epdgz may share photo.jpg: the one left keeps it
TEST_F(ImageRoutesTest, MoveCopiesAThumbnailStillInUse)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/p.png");
    Touch("Album/p.epdgz");
    Touch("Album/p.jpg", "thumb");
    char dest[256];
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/p.png", "Trip", false, dest, sizeof(dest)),
              IMAGE_MOVE_OK);
    EXPECT_EQ(Read(dir_ + "/Album/p.jpg"), "thumb");
    EXPECT_EQ(Read(dir_ + "/Trip/p.jpg"), "thumb");
    EXPECT_TRUE(Exists(dir_ + "/Album/p.epdgz"));
}

// FAT matches names regardless of case, as the listing does
TEST_F(ImageRoutesTest, MoveMatchesNamesByTheFilesystemsCaseRule)
{
    ASSERT_EQ(mkdir((dir_ + "/Trip").c_str(), 0755), 0);
    Touch("Album/Photo.png");
    Touch("Trip/PHOTO.epdgz");
    char dest[256];
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/Photo.png", "Trip", true, dest, sizeof(dest)),
              IMAGE_MOVE_EXISTS);
    EXPECT_EQ(image_routes_move(dir_.c_str(), "Album/Photo.png", "Trip", false, dest, sizeof(dest)),
              IMAGE_MOVE_OK);
}

TEST(ImageRoutesBusyTest, PicturesWaitForAnUpdateAndForTheDisplay)
{
    EXPECT_EQ(image_routes_busy_message(false, false), nullptr);
    EXPECT_STREQ(image_routes_busy_message(false, true),
                 "Display is currently updating, please wait");
    // The update is what takes longer
    for (bool display_busy : {false, true}) {
        EXPECT_STREQ(image_routes_busy_message(true, display_busy),
                     "Installing a firmware update, try again in a minute");
    }
}

TEST(ImageRoutesRecordTest, ARecordFollowsTheImageItNames)
{
    const char *from = "/sd/images/Album/Photo.png";
    const char *to = "/sd/images/Trip/Photo.png";
    EXPECT_STREQ(image_routes_record_after_move(from, from, to, false), to);
    // Another picture, or none, stays as it is
    EXPECT_EQ(image_routes_record_after_move("/sd/images/Album/b.png", from, to, false), nullptr);
    EXPECT_EQ(image_routes_record_after_move("", from, to, false), nullptr);
    EXPECT_EQ(image_routes_record_after_move(nullptr, from, to, false), nullptr);
    // FAT matches another spelling of the same name; LittleFS does not
    EXPECT_STREQ(image_routes_record_after_move("/sd/images/album/photo.PNG", from, to, true), to);
    EXPECT_EQ(image_routes_record_after_move("/sd/images/album/photo.PNG", from, to, false),
              nullptr);
}

}  // namespace
