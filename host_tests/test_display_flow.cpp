// Tests for the .current.* / thumbnail lifecycle shared by the display
// flows (display_flow.c), including what /api/current_image ends up serving
// after each flow's disposal. FS_MOUNT_POINT is redirected to a local
// directory (see CMakeLists), so every CURRENT_*_PATH lands in
// pf_storage/ under the test's working directory.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>

extern "C" {
#include "config.h"
#include "display_flow.h"

extern bool test_storage_persistent;
extern int test_jpeg_width;
extern int test_jpeg_height;
}

#include "fake_display_manager.h"

namespace
{

const char *kStorageDir = FS_MOUNT_POINT;

void RemoveTree(const std::string &dir)
{
    std::string cmd = "rm -rf '" + dir + "'";
    system(cmd.c_str());
}

void Touch(const std::string &path, const std::string &content)
{
    std::ofstream f(path, std::ios::binary);
    f << content;
}

bool Exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

std::string ReadAll(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void WriteLink(const std::string &displayed_name)
{
    // Same format as display_manager's create_image_link
    Touch(CURRENT_IMAGE_LINK, displayed_name);
}

// What /api/current_image would send: body + content type
struct Served {
    bool ok = false;
    std::string content;
    std::string type;
};

Served ServeCurrent()
{
    const char *type = nullptr;
    FILE *fp = display_flow_open_current(&type);
    if (!fp)
        return {};
    Served out;
    out.ok = true;
    char buf[256];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0)
        out.content.append(buf, n);
    fclose(fp);
    out.type = type ? type : "";
    return out;
}

class DisplayFlowTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        RemoveTree(kStorageDir);
        ASSERT_EQ(mkdir(kStorageDir, 0755), 0);
        test_storage_persistent = true;
        // The fake JPEG decoder fails unless a test gives it a frame size
        test_jpeg_width = 0;
        test_jpeg_height = 0;
    }

    void TearDown() override
    {
        RemoveTree(kStorageDir);
    }

    std::string Upload(const std::string &content = "original")
    {
        Touch(CURRENT_UPLOAD_PATH, content);
        return CURRENT_UPLOAD_PATH;
    }
};

// --- display_flow_stage_file ----------------------------------------------

TEST_F(DisplayFlowTest, StageFileMovesBmpIntoSlot)
{
    std::string src = Upload("bmp-bytes");
    const char *staged = display_flow_stage_file(src.c_str(), IMAGE_FORMAT_BMP);
    ASSERT_STREQ(staged, CURRENT_BMP_PATH);
    EXPECT_FALSE(Exists(src));
    EXPECT_EQ(ReadAll(CURRENT_BMP_PATH), "bmp-bytes");
}

TEST_F(DisplayFlowTest, StageFileMovesEpdgzIntoSlot)
{
    std::string src = Upload("epd-bytes");
    const char *staged = display_flow_stage_file(src.c_str(), IMAGE_FORMAT_EPD_GZ);
    ASSERT_STREQ(staged, CURRENT_EPD_PATH);
    EXPECT_EQ(ReadAll(CURRENT_EPD_PATH), "epd-bytes");
}

TEST_F(DisplayFlowTest, StageFileReplacesPreviousSlotContent)
{
    Touch(CURRENT_BMP_PATH, "old");
    std::string src = Upload("new");
    ASSERT_NE(display_flow_stage_file(src.c_str(), IMAGE_FORMAT_BMP), nullptr);
    EXPECT_EQ(ReadAll(CURRENT_BMP_PATH), "new");
}

TEST_F(DisplayFlowTest, StageFileFailureConsumesSource)
{
    // Occupy the slot with a directory so the rename must fail
    ASSERT_EQ(mkdir(CURRENT_BMP_PATH, 0755), 0);
    std::string src = Upload();
    EXPECT_EQ(display_flow_stage_file(src.c_str(), IMAGE_FORMAT_BMP), nullptr);
    EXPECT_FALSE(Exists(src));
}

// --- display_flow_retire_source -------------------------------------------

// A JPEG's original is kept apart from .current.jpg, which only ever holds a
// thumbnail; current_image serves the original when there is none
TEST_F(DisplayFlowTest, RetireJpgKeepsOriginalForCurrentImage)
{
    Touch(CURRENT_PNG_PATH, "stale-png");
    Touch(CURRENT_JPG_PATH, "stale-thumb");
    Touch(CURRENT_BMP_PATH, "stale-bmp");
    Touch(CURRENT_EPD_PATH, "stale-epd");
    std::string src = Upload("jpeg-original");

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_JPG, false);

    EXPECT_FALSE(Exists(CURRENT_JPG_PATH));
    EXPECT_EQ(ReadAll(CURRENT_JPG_SRC_PATH), "jpeg-original");
    WriteLink(CURRENT_JPG_PATH);
    Served served = ServeCurrent();
    ASSERT_TRUE(served.ok);
    EXPECT_EQ(served.content, "jpeg-original");
    EXPECT_EQ(served.type, "image/jpeg");
    EXPECT_FALSE(Exists(src));
    EXPECT_FALSE(Exists(CURRENT_PNG_PATH));
    EXPECT_FALSE(Exists(CURRENT_BMP_PATH));
    EXPECT_FALSE(Exists(CURRENT_EPD_PATH));
}

// The thumbnail serves the preview; the original stays beside it, to be
// drawn again (#90), until the next image replaces both
TEST_F(DisplayFlowTest, RetireJpgWithFreshThumbnailKeepsOriginalBeside)
{
    Touch(CURRENT_JPG_PATH, "fresh-thumb");
    std::string src = Upload("jpeg-original");

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_JPG, true);

    EXPECT_EQ(ReadAll(CURRENT_JPG_PATH), "fresh-thumb");
    EXPECT_EQ(ReadAll(CURRENT_JPG_SRC_PATH), "jpeg-original");
    EXPECT_FALSE(Exists(src));
    image_format_t format;
    EXPECT_STREQ(display_flow_reprocessable(CURRENT_JPG_PATH, &format), CURRENT_JPG_SRC_PATH);

    display_flow_retire_source(Upload("next").c_str(), IMAGE_FORMAT_PNG, false);
    EXPECT_FALSE(Exists(CURRENT_JPG_SRC_PATH));

    Touch(CURRENT_JPG_SRC_PATH, "stale");
    display_flow_drop_stale_current(CURRENT_EPD_PATH, false);
    EXPECT_FALSE(Exists(CURRENT_JPG_SRC_PATH));
}

TEST_F(DisplayFlowTest, RetireJpgOnMemFsKeepsNoOriginal)
{
    test_storage_persistent = false;
    std::string src = Upload("jpeg-original");
    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_JPG, true);
    EXPECT_FALSE(Exists(CURRENT_JPG_SRC_PATH));
    EXPECT_FALSE(Exists(src));
}

TEST_F(DisplayFlowTest, RetirePngKeepsOriginalForCurrentImage)
{
    Touch(CURRENT_JPG_PATH, "stale-thumb");
    std::string src = Upload("png-original");

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, false);

    EXPECT_EQ(ReadAll(CURRENT_PNG_PATH), "png-original");
    EXPECT_FALSE(Exists(CURRENT_JPG_PATH));  // stale thumbnail dropped
}

TEST_F(DisplayFlowTest, RetirePngWithFreshThumbnailKeepsBoth)
{
    Touch(CURRENT_JPG_PATH, "fresh-thumb");
    std::string src = Upload("png-original");

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, true);

    EXPECT_EQ(ReadAll(CURRENT_PNG_PATH), "png-original");
    EXPECT_EQ(ReadAll(CURRENT_JPG_PATH), "fresh-thumb");
}

TEST_F(DisplayFlowTest, RetireOnMemFsRetainsNothingFullSize)
{
    test_storage_persistent = false;
    Touch(CURRENT_PNG_PATH, "stale-png");
    Touch(CURRENT_JPG_PATH, "fresh-thumb");
    std::string src = Upload("png-original");

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, true);

    EXPECT_FALSE(Exists(src));
    EXPECT_FALSE(Exists(CURRENT_PNG_PATH));
    // Only the small fresh thumbnail survives on MemFS
    EXPECT_EQ(ReadAll(CURRENT_JPG_PATH), "fresh-thumb");
}

TEST_F(DisplayFlowTest, RetireOnMemFsDropsStaleThumbnail)
{
    test_storage_persistent = false;
    Touch(CURRENT_JPG_PATH, "stale-thumb");
    std::string src = Upload();

    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_JPG, false);

    EXPECT_FALSE(Exists(CURRENT_JPG_PATH));
}

// --- display_flow_drop_stale_current --------------------------------------

TEST_F(DisplayFlowTest, DropStaleKeepsDisplayedFileAndThumbnail)
{
    Touch(CURRENT_PNG_PATH, "png");
    Touch(CURRENT_BMP_PATH, "bmp");
    Touch(CURRENT_EPD_PATH, "epd");
    Touch(CURRENT_JPG_PATH, "thumb");

    display_flow_drop_stale_current(CURRENT_BMP_PATH, true);

    EXPECT_TRUE(Exists(CURRENT_BMP_PATH));
    EXPECT_TRUE(Exists(CURRENT_JPG_PATH));
    EXPECT_FALSE(Exists(CURRENT_PNG_PATH));
    EXPECT_FALSE(Exists(CURRENT_EPD_PATH));
}

TEST_F(DisplayFlowTest, DropStaleWithoutThumbnailDropsIt)
{
    Touch(CURRENT_EPD_PATH, "epd");
    Touch(CURRENT_JPG_PATH, "thumb");

    display_flow_drop_stale_current(CURRENT_EPD_PATH, false);

    EXPECT_TRUE(Exists(CURRENT_EPD_PATH));
    EXPECT_FALSE(Exists(CURRENT_JPG_PATH));
}

TEST_F(DisplayFlowTest, DropStaleOnMemFsKeepsNoImageFile)
{
    test_storage_persistent = false;
    Touch(CURRENT_BMP_PATH, "bmp");
    Touch(CURRENT_JPG_PATH, "thumb");

    display_flow_drop_stale_current(CURRENT_BMP_PATH, true);

    EXPECT_FALSE(Exists(CURRENT_BMP_PATH));
    EXPECT_TRUE(Exists(CURRENT_JPG_PATH));  // thumbnail kept when requested
}

// --- display_flow_open_current (what /api/current_image serves) ----------

TEST_F(DisplayFlowTest, ServeCurrentPrefersThumbnailSibling)
{
    Touch(CURRENT_PNG_PATH, "png-original");
    Touch(CURRENT_JPG_PATH, "thumb");
    WriteLink(CURRENT_PNG_PATH);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "thumb");
    EXPECT_EQ(s.type, "image/jpeg");
}

TEST_F(DisplayFlowTest, ServeCurrentFallsBackToPngOriginal)
{
    Touch(CURRENT_PNG_PATH, "png-original");
    WriteLink(CURRENT_PNG_PATH);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "png-original");
    EXPECT_EQ(s.type, "image/png");
}

TEST_F(DisplayFlowTest, ServeCurrentFallsBackToBmpOriginal)
{
    Touch(CURRENT_BMP_PATH, "bmp-original");
    WriteLink(CURRENT_BMP_PATH);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "bmp-original");
    EXPECT_EQ(s.type, "image/bmp");
}

TEST_F(DisplayFlowTest, ServeCurrentNeverServesRawEpdgz)
{
    Touch(CURRENT_EPD_PATH, "raw-panel-bytes");
    WriteLink(CURRENT_EPD_PATH);

    EXPECT_FALSE(ServeCurrent().ok);
}

TEST_F(DisplayFlowTest, ServeCurrentServesAlbumEpdgzThumbnail)
{
    // Album save: link points at the album .epdgz whose .jpg sibling is the
    // staged preview
    std::string album = std::string(kStorageDir) + "/images";
    mkdir(album.c_str(), 0755);
    album += "/Downloads";
    mkdir(album.c_str(), 0755);
    std::string image = album + "/download_42.epdgz";
    std::string thumb = album + "/download_42.jpg";
    Touch(image, "epd");
    Touch(thumb, "preview");
    WriteLink(image);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "preview");
    EXPECT_EQ(s.type, "image/jpeg");
}

TEST_F(DisplayFlowTest, ServeCurrentNoLinkReportsNothing)
{
    EXPECT_FALSE(ServeCurrent().ok);
}

TEST_F(DisplayFlowTest, ServeCurrentMissingFilesReportsNothing)
{
    WriteLink(CURRENT_PNG_PATH);  // link exists, files do not
    EXPECT_FALSE(ServeCurrent().ok);
}

// --- End-to-end flow simulations ------------------------------------------
// Each simulates one display flow's disposal + publish and asserts the API
// would serve the right thing afterwards.

TEST_F(DisplayFlowTest, JpgDirectDisplayServesOriginalAsThumbnail)
{
    // display_received_image: stream succeeded, no uploaded thumbnail
    std::string src = Upload("jpeg-original");
    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_JPG, false);
    WriteLink(CURRENT_JPG_PATH);  // pub.display_name for a JPG source

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "jpeg-original");
    EXPECT_EQ(s.type, "image/jpeg");
}

TEST_F(DisplayFlowTest, PngDirectDisplayWithThumbnailServesIt)
{
    // display_received_image: stream succeeded, multipart thumbnail provided
    std::string src = Upload("png-original");
    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, true);
    Touch(CURRENT_JPG_PATH, "uploaded-thumb");  // staged after retire
    WriteLink(CURRENT_PNG_PATH);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "uploaded-thumb");
    EXPECT_EQ(s.type, "image/jpeg");
}

TEST_F(DisplayFlowTest, PngDirectDisplayWithoutThumbnailServesOriginal)
{
    std::string src = Upload("png-original");
    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, false);
    WriteLink(CURRENT_PNG_PATH);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "png-original");
    EXPECT_EQ(s.type, "image/png");
}

TEST_F(DisplayFlowTest, UrlFetchWithDownloadedThumbnailServesIt)
{
    // fetch_stream_display, no album: thumbnail downloaded to .current.jpg
    // before display, original retired after
    Touch(CURRENT_JPG_PATH, "server-thumb");
    std::string src = Upload("png-original");
    display_flow_retire_source(src.c_str(), IMAGE_FORMAT_PNG, true);
    WriteLink(CURRENT_PNG_PATH);  // fallback_name published

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "server-thumb");
}

TEST_F(DisplayFlowTest, EpdgzFileDisplayServesDownloadedThumbnail)
{
    // fetch_display_file, no album: EPDGZ staged + displayed, downloaded
    // thumbnail kept
    Touch(CURRENT_JPG_PATH, "server-thumb");
    std::string src = Upload("epd-bytes");
    const char *staged = display_flow_stage_file(src.c_str(), IMAGE_FORMAT_EPD_GZ);
    ASSERT_NE(staged, nullptr);
    WriteLink(staged);  // display_manager_show_image records the path
    display_flow_drop_stale_current(staged, true);

    Served s = ServeCurrent();
    ASSERT_TRUE(s.ok);
    EXPECT_EQ(s.content, "server-thumb");
}

TEST_F(DisplayFlowTest, EpdgzFileDisplayWithoutThumbnailHasNoServableImage)
{
    std::string src = Upload("epd-bytes");
    const char *staged = display_flow_stage_file(src.c_str(), IMAGE_FORMAT_EPD_GZ);
    ASSERT_NE(staged, nullptr);
    WriteLink(staged);
    display_flow_drop_stale_current(staged, false);

    EXPECT_FALSE(ServeCurrent().ok);
}

// --- display_flow_read_file / display_flow_stream_file ------------------------

TEST_F(DisplayFlowTest, ReadFileReturnsTheWholeFile)
{
    std::string path = Upload(std::string(10000, 'q') + "end");
    uint8_t *buf = nullptr;
    size_t size = 0;
    ASSERT_EQ(display_flow_read_file(path.c_str(), &buf, &size), ESP_OK);
    EXPECT_EQ(std::string(reinterpret_cast<char *>(buf), size), std::string(10000, 'q') + "end");
    free(buf);
}

TEST_F(DisplayFlowTest, ReadFileFailsOnMissingOrEmptyFiles)
{
    uint8_t *buf = nullptr;
    size_t size = 0;
    EXPECT_EQ(display_flow_read_file(CURRENT_PNG_PATH, &buf, &size), ESP_FAIL);
    EXPECT_EQ(display_flow_read_file(Upload("").c_str(), &buf, &size), ESP_FAIL);
    EXPECT_EQ(buf, nullptr);
}

// A minimal JPEG frame header; the host's fake esp_jpeg supplies the pixels
std::string MinimalJpeg(int w, int h)
{
    const unsigned char head[] = {0xFF,
                                  0xD8,
                                  0xFF,
                                  0xC0,
                                  0x00,
                                  0x11,
                                  0x08,
                                  (unsigned char) (h >> 8),
                                  (unsigned char) h,
                                  (unsigned char) (w >> 8),
                                  (unsigned char) w,
                                  0x03,
                                  0x01,
                                  0x22,
                                  0x00,
                                  0x02,
                                  0x11,
                                  0x01,
                                  0x03,
                                  0x11,
                                  0x01,
                                  0xFF,
                                  0xDA,
                                  0x00,
                                  0x0C,
                                  0x03,
                                  0x01,
                                  0x00,
                                  0x02,
                                  0x11,
                                  0x03,
                                  0x11,
                                  0x00,
                                  0x3F,
                                  0x00};
    return std::string(reinterpret_cast<const char *>(head), sizeof(head));
}

// Non-PNG sources are read into RAM and processed; release_source drops the
// file once that copy exists (MemFS keeps it in PSRAM)
TEST_F(DisplayFlowTest, StreamFileDisplaysJpegAndReleasesTheSource)
{
    test_jpeg_width = 160;
    test_jpeg_height = 96;
    fake_display_reset();
    std::string kept = Upload(MinimalJpeg(160, 96));
    display_publish_t pub = {.display_name = CURRENT_JPG_PATH};
    ASSERT_EQ(display_flow_stream_file(kept.c_str(), IMAGE_FORMAT_JPG, DITHER_FLOYD_STEINBERG, &pub,
                                       false),
              ESP_OK);
    EXPECT_TRUE(fake_display_was_shown());
    EXPECT_STREQ(fake_display_pub_display_name(), CURRENT_JPG_PATH);
    EXPECT_TRUE(Exists(kept));

    ASSERT_EQ(display_flow_stream_file(kept.c_str(), IMAGE_FORMAT_JPG, DITHER_FLOYD_STEINBERG, &pub,
                                       true),
              ESP_OK);
    EXPECT_FALSE(Exists(kept));
    test_jpeg_width = 0;
    test_jpeg_height = 0;
}

// The upload handler answers "Failed to display image" for a failed panel,
// not a processing error
TEST_F(DisplayFlowTest, StreamFileReportsAFailedPanel)
{
    test_jpeg_width = 160;
    test_jpeg_height = 96;
    fake_display_reset();
    fake_display_end_returns(DISPLAY_ERR_PANEL);
    std::string kept = Upload(MinimalJpeg(160, 96));
    display_publish_t pub = {.display_name = CURRENT_JPG_PATH};
    EXPECT_EQ(display_flow_stream_file(kept.c_str(), IMAGE_FORMAT_JPG, DITHER_FLOYD_STEINBERG, &pub,
                                       false),
              DISPLAY_ERR_PANEL);
    fake_display_reset();
    test_jpeg_width = 0;
    test_jpeg_height = 0;
}

TEST_F(DisplayFlowTest, StreamFileReportsUnreadableSources)
{
    EXPECT_EQ(display_flow_stream_file(CURRENT_UPLOAD_PATH, IMAGE_FORMAT_JPG,
                                       DITHER_FLOYD_STEINBERG, nullptr, true),
              ESP_FAIL);
    // PNGs go through the file-backed path
    EXPECT_EQ(display_flow_stream_file(CURRENT_UPLOAD_PATH, IMAGE_FORMAT_PNG,
                                       DITHER_FLOYD_STEINBERG, nullptr, false),
              ESP_FAIL);
    // An undecodable JPEG is still released, and the failure reported
    std::string path = Upload("not a jpeg");
    EXPECT_NE(display_flow_stream_file(path.c_str(), IMAGE_FORMAT_JPG, DITHER_FLOYD_STEINBERG,
                                       nullptr, true),
              ESP_OK);
    EXPECT_FALSE(Exists(path));
}

// A hotspot session puts the last picture back on the panel (#90): one drawn
// as it is stored, never an original that was processed for the panel
// --- boot cleanup -----------------------------------------------------------

// A BMP staged for display, then a restart before the link moved to it: the
// panel and the link still show the PNG, and the 5.6 MB BMP filled the
// storage for good
TEST_F(DisplayFlowTest, BootDropsAFullSizeFileTheLinkDoesNotName)
{
    Touch(CURRENT_PNG_PATH, "png original");
    Touch(CURRENT_JPG_PATH, "png thumbnail");
    Touch(CURRENT_BMP_PATH, "never displayed");
    WriteLink(CURRENT_PNG_PATH);

    display_flow_clean_at_boot();

    EXPECT_FALSE(Exists(CURRENT_BMP_PATH));
    EXPECT_EQ(ReadAll(CURRENT_PNG_PATH), "png original");
    EXPECT_EQ(ServeCurrent().content, "png thumbnail");
}

TEST_F(DisplayFlowTest, BootDropsDownloadsAndUploadsCutShort)
{
    Touch(CURRENT_BMP_PATH, "bmp");
    WriteLink(CURRENT_BMP_PATH);
    Touch(CURRENT_UPLOAD_PATH, "half a download");
    Touch(CURRENT_THUMB_UPLOAD_PATH, "its thumbnail");
    Touch(std::string(kStorageDir) + "/" + CURRENT_MULTIPART_UPLOAD_NAME, "half an upload");

    display_flow_clean_at_boot();

    EXPECT_FALSE(Exists(CURRENT_UPLOAD_PATH));
    EXPECT_FALSE(Exists(CURRENT_THUMB_UPLOAD_PATH));
    EXPECT_FALSE(Exists(std::string(kStorageDir) + "/" + CURRENT_MULTIPART_UPLOAD_NAME));
    EXPECT_EQ(ReadAll(CURRENT_BMP_PATH), "bmp");
}

// A JPEG on the panel is linked as .current.jpg; its original is kept beside
TEST_F(DisplayFlowTest, BootKeepsTheOriginalOfALinkedJpeg)
{
    Touch(CURRENT_JPG_PATH, "thumbnail");
    Touch(CURRENT_JPG_SRC_PATH, "jpeg original");
    Touch(CURRENT_EPD_PATH, "stale");
    WriteLink(CURRENT_JPG_PATH);

    display_flow_clean_at_boot();

    EXPECT_EQ(ReadAll(CURRENT_JPG_SRC_PATH), "jpeg original");
    EXPECT_EQ(ReadAll(CURRENT_JPG_PATH), "thumbnail");
    EXPECT_FALSE(Exists(CURRENT_EPD_PATH));
}

// An album picture on the panel: nothing in .current.* is the panel's
TEST_F(DisplayFlowTest, BootDropsEveryOriginalWhenTheLinkNamesAnAlbum)
{
    std::string album = std::string(kStorageDir) + "/a.epdgz";
    Touch(album, "album");
    Touch(CURRENT_PNG_PATH, "png");
    Touch(CURRENT_BMP_PATH, "bmp");
    Touch(CURRENT_EPD_PATH, "epd");
    Touch(CURRENT_JPG_SRC_PATH, "jpg");
    WriteLink(album);

    display_flow_clean_at_boot();

    EXPECT_FALSE(Exists(CURRENT_PNG_PATH));
    EXPECT_FALSE(Exists(CURRENT_BMP_PATH));
    EXPECT_FALSE(Exists(CURRENT_EPD_PATH));
    EXPECT_FALSE(Exists(CURRENT_JPG_SRC_PATH));
    EXPECT_EQ(ReadAll(album), "album");
}

TEST_F(DisplayFlowTest, BootWithoutALinkKeepsNoOriginal)
{
    Touch(CURRENT_PNG_PATH, "png");
    Touch(CURRENT_BMP_PATH, "bmp");

    display_flow_clean_at_boot();

    EXPECT_FALSE(Exists(CURRENT_PNG_PATH));
    EXPECT_FALSE(Exists(CURRENT_BMP_PATH));
}

TEST(DisplayFlowReplayableTest, ImagesDrawnAsStoredOnly)
{
    for (std::string path :
         {std::string(FS_MOUNT_POINT "/.current.epdgz"),
          std::string(FS_MOUNT_POINT "/.current.bmp"), std::string(IMAGE_DIRECTORY "/Trips/a.PNG"),
          std::string(IMAGE_DIRECTORY "/Trips/b.bmp"),
          std::string(IMAGE_DIRECTORY "/Downloads/c.epdgz")}) {
        EXPECT_TRUE(display_flow_replayable(path.c_str())) << path;
    }
    for (std::string path :
         {std::string(FS_MOUNT_POINT "/.current.png"), std::string(FS_MOUNT_POINT "/.current.jpg"),
          std::string(IMAGE_DIRECTORY "/a.jpg"), std::string(IMAGE_DIRECTORY "x/a.png"),
          std::string(FS_MOUNT_POINT "/noext"), std::string("")}) {
        EXPECT_FALSE(display_flow_replayable(path.c_str())) << path;
    }
    EXPECT_FALSE(display_flow_replayable(nullptr));
}

// ...while a pushed PNG or JPEG original is processed again (#90)
TEST_F(DisplayFlowTest, PushedOriginalsAreProcessedAgain)
{
    image_format_t format = IMAGE_FORMAT_BMP;
    EXPECT_STREQ(display_flow_reprocessable(FS_MOUNT_POINT "/.current.png", &format),
                 CURRENT_PNG_PATH);
    EXPECT_EQ(format, IMAGE_FORMAT_PNG);
    EXPECT_STREQ(display_flow_reprocessable(FS_MOUNT_POINT "/.current.jpg", &format),
                 CURRENT_JPG_SRC_PATH);
    EXPECT_EQ(format, IMAGE_FORMAT_JPG);
    EXPECT_EQ(display_flow_reprocessable(FS_MOUNT_POINT "/.current.epdgz", &format), nullptr);
    EXPECT_EQ(display_flow_reprocessable(IMAGE_DIRECTORY "/Trips/a.jpg", &format), nullptr);
    EXPECT_EQ(display_flow_reprocessable(nullptr, &format), nullptr);
}

}  // namespace
