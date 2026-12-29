// The image processor built without CONFIG_SPIRAM (OpenPaper 7, PicPak): it
// shows prepared PNGs and refuses anything it would have to convert. The heap
// stub still reports PSRAM, so these fail if the build option is ignored.

#include <gtest/gtest.h>
#include <png.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

extern "C" {
#include "esp_heap_caps.h"
#include "fake_display_manager.h"
#include "image_processor.h"

extern int test_board_display_width;
extern int test_board_display_height;
extern const char *test_board_display_type;
}

namespace
{

class ImageNoPsramTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        ASSERT_GT(heap_caps_get_total_size(MALLOC_CAP_SPIRAM), 0u);
        test_board_display_width = 800;
        test_board_display_height = 480;
        test_board_display_type = "spectra6";
        fake_display_reset();
        ASSERT_EQ(image_processor_init(), ESP_OK);
        path_ = ::testing::TempDir() + "no_psram_" + std::to_string(getpid()) + ".png";
    }

    void TearDown() override
    {
        unlink(path_.c_str());
    }

    void WritePng(int w, int h, uint8_t r, uint8_t g, uint8_t b)
    {
        std::vector<uint8_t> rgb;
        for (int i = 0; i < w * h; i++) {
            rgb.insert(rgb.end(), {r, g, b});
        }
        png_image image = {};
        image.version = PNG_IMAGE_VERSION;
        image.width = w;
        image.height = h;
        image.format = PNG_FORMAT_RGB;
        ASSERT_TRUE(png_image_write_to_file(&image, path_.c_str(), 0, rgb.data(), 0, nullptr));
    }

    esp_err_t DisplayPng()
    {
        return image_processor_process_or_display_png(path_.c_str(), DITHER_FLOYD_STEINBERG,
                                                      nullptr, false);
    }

    void ExpectRefused(esp_err_t err)
    {
        EXPECT_EQ(err, ESP_ERR_NOT_SUPPORTED);
        EXPECT_NE(std::string(image_processor_get_last_error()).find("pictures prepared"),
                  std::string::npos);
        EXPECT_FALSE(fake_display_was_shown());
    }

    std::string path_;
};

TEST_F(ImageNoPsramTest, PreparedPngIsShown)
{
    WritePng(800, 480, 255, 0, 0);
    ASSERT_EQ(DisplayPng(), ESP_OK) << image_processor_get_last_error();
    EXPECT_TRUE(fake_display_was_shown());
}

TEST_F(ImageNoPsramTest, PngToConvertIsRefused)
{
    WritePng(800, 480, 10, 120, 200);  // not a color of the panel
    ExpectRefused(DisplayPng());
    WritePng(400, 240, 255, 0, 0);  // not its size
    ExpectRefused(DisplayPng());
}

TEST_F(ImageNoPsramTest, JpegAndFileConversionAreRefused)
{
    EXPECT_FALSE(image_processor_can_convert());
    const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xC0, 0, 0, 0, 0};
    ExpectRefused(image_processor_process_to_display(jpg, sizeof(jpg), IMAGE_FORMAT_JPG,
                                                     DITHER_FLOYD_STEINBERG, nullptr));
    WritePng(400, 240, 255, 0, 0);
    ExpectRefused(
        image_processor_process(path_.c_str(), (path_ + ".out").c_str(), DITHER_FLOYD_STEINBERG));
}

}  // namespace
