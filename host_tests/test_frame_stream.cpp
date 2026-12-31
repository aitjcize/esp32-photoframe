// Frames sent to the panel row by row (frame_stream.c), against a fake panel
// that keeps what reaches it: the rows, the badge over them, the saved copy
// without it, the file formats, and what a failure leaves behind.

#include <gtest/gtest.h>
#include <png.h>
#include <unistd.h>
#include <zlib.h>

#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "display_manager.h"
#include "epaper.h"
#include "frame_stream.h"

extern int test_board_display_width;
extern int test_board_display_height;
extern const char *test_board_display_type;
}

namespace
{
using Bytes = std::vector<uint8_t>;

const int kWidth = 6, kHeight = 4;
const char *kSnapshot = "frame_stream_snapshot.epdgz";
const char *kFile = "frame_stream_file";

struct {
    bool answers, refreshes;
    bool flipped, open, shown;
    int ends;
    Bytes pixels;
} panel;

Bytes Gunzip(const char *path)
{
    Bytes out(4096);
    gzFile f = gzopen(path, "rb");
    int n = f ? gzread(f, out.data(), out.size()) : -1;
    if (f)
        gzclose(f);
    out.resize(n > 0 ? n : 0);
    return out;
}

void Write(const std::string &path, const Bytes &data)
{
    FILE *f = fopen(path.c_str(), "wb");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}

class FrameStream : public testing::Test
{
   protected:
    void SetUp() override
    {
        panel = {};
        panel.answers = panel.refreshes = true;
        test_board_display_width = kWidth;
        test_board_display_height = kHeight;
        test_board_display_type = "spectra6";
        // Each test its own directory: ctest runs them at once
        std::string dir = ::testing::TempDir() + "frame_stream_XXXXXX";
        ASSERT_NE(mkdtemp(dir.data()), nullptr);
        ASSERT_EQ(chdir(dir.c_str()), 0);
        dir_ = dir;
    }
    void TearDown() override
    {
        unlink(kSnapshot);
        for (const char *ext : {".epdgz", ".png", ".bmp"})
            unlink((std::string(kFile) + ext).c_str());
        chdir("/");
        rmdir(dir_.c_str());
    }

    std::string dir_;

    // Show a file and return what reached the panel
    esp_err_t Show(const std::string &path)
    {
        EXPECT_EQ(frame_stream_begin(nullptr, false, nullptr, 0), ESP_OK);
        esp_err_t err = frame_stream_send_file(path.c_str());
        frame_stream_end(err == ESP_OK, nullptr);
        return err;
    }
};

// Red, green, blue / white, black, yellow: two rows of three
const uint8_t kRgb[2][9] = {{255, 0, 0, 0, 255, 0, 0, 0, 255},
                            {255, 255, 255, 0, 0, 0, 255, 255, 0}};
// The same on the 6x4 panel, the rest white
const Bytes kShown = {0x36, 0x51, 0x11, 0x10, 0x21, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};

Bytes Bmp(bool top_down)
{
    Bytes b(54, 0);
    auto put = [&](int at, int32_t v) {
        for (int i = 0; i < 4; i++)
            b[at + i] = (uint8_t) ((uint32_t) v >> (8 * i));
    };
    b[0] = 'B';
    b[1] = 'M';
    put(10, 54);
    put(18, 3);
    put(22, top_down ? -2 : 2);
    b[28] = 24;
    for (int i = 0; i < 2; i++) {
        const uint8_t *row = kRgb[top_down ? i : 1 - i];
        for (int x = 0; x < 3; x++)
            b.insert(b.end(), {row[x * 3 + 2], row[x * 3 + 1], row[x * 3]});
        b.insert(b.end(), 3, 0);  // rows are padded to 4 bytes
    }
    return b;
}

void WritePng(const std::string &path, int interlace)
{
    FILE *f = fopen(path.c_str(), "wb");
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    png_init_io(png, f);
    png_set_IHDR(png, info, 3, 2, 8, PNG_COLOR_TYPE_RGB, interlace, PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    png_bytep rows[2] = {(png_bytep) kRgb[0], (png_bytep) kRgb[1]};
    png_write_image(png, rows);
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    fclose(f);
}

TEST_F(FrameStream, PadsTheRowsNotSentWithWhite)
{
    ASSERT_EQ(frame_stream_begin(nullptr, true, nullptr, 0), ESP_OK);
    EXPECT_TRUE(panel.flipped);
    frame_stream_send_rgb_row(kRgb[0], 3);
    frame_stream_send_rgb_row(kRgb[1], 3);
    EXPECT_EQ(frame_stream_rows_sent(), 2);
    esp_err_t snapshot = ESP_FAIL;
    EXPECT_EQ(frame_stream_end(true, &snapshot), ESP_OK);
    EXPECT_EQ(snapshot, ESP_OK);  // none asked for
    EXPECT_EQ(panel.pixels, kShown);
    EXPECT_TRUE(panel.shown);
}

TEST_F(FrameStream, PadsAGrayPanelWithItsOwnWhite)
{
    test_board_display_type = "gc16";
    ASSERT_EQ(frame_stream_begin(nullptr, false, nullptr, 0), ESP_OK);
    EXPECT_EQ(frame_stream_end(true, nullptr), ESP_OK);
    EXPECT_EQ(panel.pixels, Bytes(12, 0xFF));
}

TEST_F(FrameStream, ClipsRowsBeyondTheFrame)
{
    ASSERT_EQ(frame_stream_begin(nullptr, false, nullptr, 0), ESP_OK);
    Bytes wide(3 * 20, 0);
    for (int y = 0; y < kHeight + 3; y++) {
        frame_stream_send_rgb_row(wide.data(), 20);
    }
    EXPECT_EQ(frame_stream_end(true, nullptr), ESP_OK);
    EXPECT_EQ(panel.pixels, Bytes(12, 0x00));
}

TEST_F(FrameStream, TheOverlayIsShownButNotSaved)
{
    // Off the right edge too: it is clipped
    const frame_rect_t badge[] = {{4, 1, 7, 2, 3}, {5, 2, 5, 2, 0}};
    ASSERT_EQ(frame_stream_begin(kSnapshot, false, badge, 2), ESP_OK);
    esp_err_t snapshot = ESP_FAIL;
    EXPECT_EQ(frame_stream_end(true, &snapshot), ESP_OK);
    EXPECT_EQ(snapshot, ESP_OK);
    EXPECT_EQ(panel.pixels,
              (Bytes{0x11, 0x11, 0x11, 0x11, 0x11, 0x33, 0x11, 0x11, 0x30, 0x11, 0x11, 0x11}));
    EXPECT_EQ(Gunzip(kSnapshot), Bytes(12, 0x11));
}

TEST_F(FrameStream, ASnapshotShowsAgain)
{
    ASSERT_EQ(frame_stream_begin(kSnapshot, false, nullptr, 0), ESP_OK);
    frame_stream_send_rgb_row(kRgb[0], 3);
    frame_stream_send_rgb_row(kRgb[1], 3);
    ASSERT_EQ(frame_stream_end(true, nullptr), ESP_OK);
    panel.pixels.clear();
    EXPECT_EQ(Show(kSnapshot), ESP_OK);
    EXPECT_EQ(panel.pixels, kShown);
}

TEST_F(FrameStream, AnAbandonedFrameShowsAndSavesNothing)
{
    ASSERT_EQ(frame_stream_begin(kSnapshot, false, nullptr, 0), ESP_OK);
    frame_stream_send_rgb_row(kRgb[0], 3);
    esp_err_t snapshot = ESP_OK;
    EXPECT_EQ(frame_stream_end(false, &snapshot), ESP_OK);
    EXPECT_NE(snapshot, ESP_OK);
    EXPECT_FALSE(panel.shown);
    EXPECT_NE(access(kSnapshot, F_OK), 0);
}

TEST_F(FrameStream, ASnapshotThatCannotBeWrittenStillShows)
{
    ASSERT_EQ(frame_stream_begin("no_such_directory/x.epdgz", false, nullptr, 0), ESP_OK);
    esp_err_t snapshot = ESP_OK;
    EXPECT_EQ(frame_stream_end(true, &snapshot), ESP_OK);
    EXPECT_NE(snapshot, ESP_OK);
    EXPECT_TRUE(panel.shown);
}

TEST_F(FrameStream, ASilentPanelIsReleasedAndSavesNothing)
{
    panel.answers = false;
    EXPECT_EQ(frame_stream_begin(kSnapshot, false, nullptr, 0), DISPLAY_ERR_PANEL);
    EXPECT_EQ(panel.ends, 1);
    EXPECT_NE(access(kSnapshot, F_OK), 0);
}

TEST_F(FrameStream, AFailedRefreshIsReported)
{
    panel.refreshes = false;
    ASSERT_EQ(frame_stream_begin(nullptr, false, nullptr, 0), ESP_OK);
    EXPECT_EQ(frame_stream_end(true, nullptr), DISPLAY_ERR_PANEL);
}

TEST_F(FrameStream, ShowsBmpAndPngFiles)
{
    const std::string file(kFile);
    for (bool top_down : {false, true}) {
        Write(file + ".bmp", Bmp(top_down));
        panel.pixels.clear();
        EXPECT_EQ(Show(file + ".bmp"), ESP_OK);
        EXPECT_EQ(panel.pixels, kShown) << top_down;
    }
    WritePng(file + ".png", PNG_INTERLACE_NONE);
    panel.pixels.clear();
    EXPECT_EQ(Show(file + ".png"), ESP_OK);
    EXPECT_EQ(panel.pixels, kShown);
}

TEST_F(FrameStream, ABrokenFileLeavesThePicture)
{
    const std::string file(kFile);
    WritePng(file + ".png", PNG_INTERLACE_ADAM7);
    EXPECT_NE(Show(file + ".png"), ESP_OK);
    Write(file + ".png", {1, 2, 3});
    EXPECT_NE(Show(file + ".png"), ESP_OK);
    Bytes bmp = Bmp(false);
    bmp.resize(60);
    Write(file + ".bmp", bmp);
    EXPECT_NE(Show(file + ".bmp"), ESP_OK);
    // INT32_MIN has no positive counterpart
    bmp = Bmp(false);
    bmp[22] = bmp[23] = bmp[24] = 0;
    bmp[25] = 0x80;
    Write(file + ".bmp", bmp);
    EXPECT_NE(Show(file + ".bmp"), ESP_OK);
    // Pixels further in than a 32-bit file offset reaches
    bmp = Bmp(false);
    bmp[10] = bmp[11] = bmp[12] = 0xFF;
    bmp[13] = 0x7F;
    Write(file + ".bmp", bmp);
    EXPECT_NE(Show(file + ".bmp"), ESP_OK);
    Write(file + ".epdgz", {1, 2, 3});
    EXPECT_NE(Show(file + ".epdgz"), ESP_OK);
    EXPECT_NE(Show("missing.epdgz"), ESP_OK);
    EXPECT_FALSE(panel.shown);
}
}  // namespace

extern "C" bool epaper_stream_begin(bool flip_180)
{
    EXPECT_FALSE(panel.open);
    panel.open = true;
    panel.flipped = flip_180;
    return panel.answers;
}

extern "C" void epaper_stream_write(const uint8_t *data, size_t len)
{
    EXPECT_TRUE(panel.open);
    panel.pixels.insert(panel.pixels.end(), data, data + len);
}

extern "C" bool epaper_stream_end(bool refresh)
{
    EXPECT_TRUE(panel.open);
    panel.open = false;
    panel.ends++;
    panel.shown = refresh && panel.answers && panel.refreshes;
    return panel.answers && (!refresh || panel.refreshes);
}
