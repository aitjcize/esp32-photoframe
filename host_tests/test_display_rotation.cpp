// Rotating from storage (display_manager.c) with the real album manager: the
// albums live in a temporary directory and only drawing a picture is faked.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "GUI_BMPfile.h"
#include "GUI_EPDGZfile.h"
#include "GUI_PNGfile.h"
#include "album_manager.h"
#include "board_hal.h"
#include "config.h"
#include "config_manager.h"
#include "display_flow.h"
#include "display_manager.h"
#include "epaper.h"
#include "frame_stream.h"
#include "heap_log.h"
#include "processing_settings.h"
#include "storage.h"

extern bool test_storage_persistent;
}

static std::vector<std::string> g_drawn;
static int32_t g_last_index;
static int g_rotation_deg;
// What the panel shows, a row after another, by either way to it
static std::vector<uint8_t> g_panel;
static bool g_stream_flip;

// What the rotation reaches: a picture counts as drawn when it can be read
extern "C" {
int test_board_display_width = 8;
int test_board_display_height = 4;
const char *test_board_display_type = "spectra6";

int GUI_ReadEPDGZ(const char *path)
{
    if (access(path, R_OK) != 0) {
        return 1;
    }
    g_drawn.push_back(path);
    return 0;
}

// Without a frame buffer the rows go to the panel through these
esp_err_t frame_stream_begin(const char *, bool flip_180, const frame_rect_t *, int)
{
    g_panel.clear();
    g_stream_flip = flip_180;
    return ESP_OK;
}
esp_err_t frame_stream_send_file(const char *path)
{
    return GUI_ReadEPDGZ(path) == 0 ? ESP_OK : ESP_FAIL;
}
esp_err_t frame_stream_end(bool, esp_err_t *)
{
    // As the panel's controller does it
    if (g_stream_flip) {
        std::reverse(g_panel.begin(), g_panel.end());
        for (uint8_t &b : g_panel) {
            b = (uint8_t) (b << 4 | b >> 4);
        }
    }
    return ESP_OK;
}
size_t frame_stream_row_bytes(void)
{
    return 4;
}
static uint8_t g_stream_row[4];
uint8_t *frame_stream_row(void)
{
    return g_stream_row;
}
int frame_stream_rows_sent(void)
{
    return 0;
}
void frame_stream_send_row(void)
{
    g_panel.insert(g_panel.end(), g_stream_row, g_stream_row + 4);
}
void frame_stream_set_pixel(uint8_t *, int, uint8_t) {}
void frame_stream_send_rgb_row(const uint8_t *, int) {}

bool epaper_display(uint8_t *frame)
{
    g_panel.assign(frame, frame + 4 * test_board_display_height);
    return true;
}
bool config_manager_get_auto_rotate(void)
{
    return true;
}
int32_t config_manager_get_last_index(void)
{
    return g_last_index;
}
void config_manager_set_last_index(int32_t index)
{
    g_last_index = index;
}
storage_type_t storage_get_type(void)
{
    return STORAGE_TYPE_SDCARD;
}
int config_manager_get_display_rotation_deg(void)
{
    return g_rotation_deg;
}
bool config_manager_get_low_battery_indicator(void)
{
    return false;
}
const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = 0;
    return nullptr;
}
void heap_log(const char *, const char *) {}

// Linked by the rest of display_manager.c, never reached here
int config_manager_get_low_battery_threshold(void)
{
    return 0;
}
bool board_hal_is_battery_connected(void)
{
    return false;
}
bool board_hal_is_usb_connected(void)
{
    return true;
}
bool board_hal_is_charging(void)
{
    return false;
}
int board_hal_get_battery_percent(void)
{
    return -1;
}
void epaper_clear(uint8_t *, uint8_t) {}
UBYTE GUI_ReadPng_RGB_6Color(const char *, UWORD, UWORD)
{
    return 1;
}
UBYTE GUI_ReadPng_Gray16(const char *, UWORD, UWORD)
{
    return 1;
}
UBYTE GUI_ReadBmp_RGB_6Color(const char *, UWORD, UWORD)
{
    return 1;
}
UBYTE GUI_ReadBmp_RGB_Gray16(const char *, UWORD, UWORD)
{
    return 1;
}
bool display_flow_replayable(const char *)
{
    return false;
}
const char *display_flow_reprocessable(const char *, image_format_t *)
{
    return nullptr;
}
esp_err_t display_flow_stream_file(const char *, image_format_t, dither_algorithm_t,
                                   const display_publish_t *, bool)
{
    return ESP_FAIL;
}
dither_algorithm_t processing_settings_get_dithering_algorithm(void)
{
    return (dither_algorithm_t) 0;
}
}

namespace
{

const std::string IMAGES = IMAGE_DIRECTORY;

class DisplayRotationTest : public ::testing::TestWithParam<bool>
{
   protected:
    void SetUp() override
    {
        char cwd[4096];
        ASSERT_NE(getcwd(cwd, sizeof(cwd)), nullptr);
        old_cwd_ = cwd;
        std::string tmpl = ::testing::TempDir() + "rotation_XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        dir_ = buf.data();
        ASSERT_EQ(chdir(dir_.c_str()), 0);
        ASSERT_EQ(mkdir(FS_MOUNT_POINT, 0755), 0);

        fake_nvs_reset();
        fake_nvs_put_str(NVS_NAMESPACE, NVS_ENABLED_ALBUMS_KEY, "Holiday,Trip");
        test_storage_persistent = true;
        g_drawn.clear();
        g_last_index = -1;
        g_rotation_deg = 0;
        ASSERT_EQ(album_manager_init(), ESP_OK);
        ASSERT_EQ(display_manager_init(), ESP_OK);
        AddAlbum("Holiday");
        AddAlbum("Trip");
    }

    void TearDown() override
    {
        ASSERT_EQ(chdir(old_cwd_.c_str()), 0);
        std::string cmd = "rm -rf '" + dir_ + "'";
        system(cmd.c_str());
    }

    void AddAlbum(const std::string &name)
    {
        ASSERT_EQ(mkdir((IMAGES + "/" + name).c_str(), 0755), 0);
        std::ofstream(IMAGES + "/" + name + "/one.epdgz") << "x";
    }

    bool Rotate()
    {
        return display_manager_rotate_from_storage(GetParam());
    }

    static std::string SavedAlbums()
    {
        std::string v;
        return fake_nvs_get_str_value(NVS_NAMESPACE, NVS_ENABLED_ALBUMS_KEY, &v) ? v : "<missing>";
    }

    std::string old_cwd_;
    std::string dir_;
};

// #195: a card that doesn't answer must not cost the user their albums
TEST_P(DisplayRotationTest, StorageThatDoesNotAnswerKeepsTheAlbumsEnabled)
{
    ASSERT_EQ(rename(IMAGES.c_str(), "gone"), 0);
    EXPECT_FALSE(Rotate());
    EXPECT_TRUE(g_drawn.empty());
    EXPECT_EQ(SavedAlbums(), "Holiday,Trip");

    ASSERT_EQ(rename("gone", IMAGES.c_str()), 0);
    EXPECT_TRUE(Rotate());
    EXPECT_EQ(g_drawn.size(), 1u);
}

TEST_P(DisplayRotationTest, AMissingAlbumIsSkippedAndStaysEnabled)
{
    ASSERT_EQ(rename((IMAGES + "/Holiday").c_str(), "gone"), 0);
    EXPECT_TRUE(Rotate());
    EXPECT_EQ(g_drawn, (std::vector<std::string>{IMAGES + "/Trip/one.epdgz"}));
    EXPECT_EQ(SavedAlbums(), "Holiday,Trip");
}

INSTANTIATE_TEST_SUITE_P(Modes, DisplayRotationTest, ::testing::Bool(),
                         [](const auto &info) { return info.param ? "Sequential" : "Random"; });

// The setup screens: pixel x of row y is the nibble y + x + 1
esp_err_t FillRow(void *, int y, uint8_t *row)
{
    for (int i = 0; i < 4; i++) {
        row[i] = (uint8_t) ((y + 2 * i + 1) << 4 | (y + 2 * i + 2));
    }
    return ESP_OK;
}

class BuiltInScreenTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        g_panel.clear();
        ASSERT_EQ(display_manager_init(), ESP_OK);
    }
    void TearDown() override
    {
        g_rotation_deg = 0;
    }
};

TEST_F(BuiltInScreenTest, IsShownAsItIsOnAPanelTheRightWayUp)
{
    g_rotation_deg = 0;
    ASSERT_EQ(display_manager_show_rows(FillRow, nullptr), ESP_OK);
    EXPECT_EQ(g_panel, (std::vector<uint8_t>{0x12, 0x34, 0x56, 0x78,  //
                                             0x23, 0x45, 0x67, 0x89,  //
                                             0x34, 0x56, 0x78, 0x9A,  //
                                             0x45, 0x67, 0x89, 0xAB}));
}

// The PhotoPainter's and the OpenPaper 7's panels are mounted upside down
TEST_F(BuiltInScreenTest, IsTurnedLikeAPicture)
{
    g_rotation_deg = 180;
    ASSERT_EQ(display_manager_show_rows(FillRow, nullptr), ESP_OK);
    EXPECT_EQ(g_panel, (std::vector<uint8_t>{0xBA, 0x98, 0x76, 0x54,  //
                                             0xA9, 0x87, 0x65, 0x43,  //
                                             0x98, 0x76, 0x54, 0x32,  //
                                             0x87, 0x65, 0x43, 0x21}));
}

}  // namespace
