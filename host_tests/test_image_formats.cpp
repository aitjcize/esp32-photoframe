// Image processor entry points beyond the PNG pipeline characterization in
// test_image_pipeline.cpp: format detection, the JPEG decode path (against a
// fake esp_jpeg that reports a frame size and fills the output), the PNG
// layouts that stream and the ones that take the buffered decode, the limits
// on oversized sources, and file-to-file processing into a PNG.

#include <gtest/gtest.h>
#include <png.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include "config_manager.h"
#include "fake_display_manager.h"
#include "image_processor.h"
#include "processing_settings.h"

extern int test_board_display_width;
extern int test_board_display_height;
extern const char *test_board_display_type;
extern display_orientation_t test_display_orientation;
extern scale_mode_t test_scale_mode;
extern const char *test_background_color;
extern int test_jpeg_width;
extern int test_jpeg_height;
extern esp_err_t test_jpeg_decode_result;
extern uint8_t test_jpeg_rgb[3];
extern int test_jpeg_last_scale;
}

namespace
{

using Bytes = std::vector<uint8_t>;

// Encode a PNG of any layout; row(y) gives the raw packed bytes of row y
Bytes EncodeRaw(int w, int h, int color_type, int bit_depth, bool interlaced,
                const std::function<Bytes(int y)> &row, bool with_trns = false)
{
    Bytes out;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        return {};
    }
    png_set_write_fn(
        png, &out,
        [](png_structp p, png_bytep data, png_size_t len) {
            auto *vec = static_cast<Bytes *>(png_get_io_ptr(p));
            vec->insert(vec->end(), data, data + len);
        },
        nullptr);
    png_set_IHDR(png, info, w, h, bit_depth, color_type,
                 interlaced ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        png_color pal[2] = {{255, 0, 0}, {0, 0, 255}};
        png_set_PLTE(png, info, pal, 2);
    }
    if (with_trns) {
        png_color_16 trans = {};
        png_set_tRNS(png, info, nullptr, 0, &trans);
    }
    png_write_info(png, info);
    std::vector<Bytes> rows(h);
    std::vector<png_bytep> ptrs(h);
    for (int y = 0; y < h; y++) {
        rows[y] = row(y);
        ptrs[y] = rows[y].data();
    }
    png_write_image(png, ptrs.data());
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return out;
}

Bytes SolidRgb(int w, int h, uint8_t r, uint8_t g, uint8_t b, bool interlaced = false)
{
    return EncodeRaw(w, h, PNG_COLOR_TYPE_RGB, 8, interlaced, [&](int) {
        Bytes row(static_cast<size_t>(w) * 3);
        for (int x = 0; x < w; x++) {
            row[x * 3] = r;
            row[x * 3 + 1] = g;
            row[x * 3 + 2] = b;
        }
        return row;
    });
}

// The smallest JPEG the header check accepts: SOI, SOF0 with the frame size,
// SOS. The fake decoder supplies the pixels.
Bytes MinimalJpeg(int w, int h)
{
    Bytes j = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x11, 0x08};
    j.push_back(static_cast<uint8_t>(h >> 8));
    j.push_back(static_cast<uint8_t>(h));
    j.push_back(static_cast<uint8_t>(w >> 8));
    j.push_back(static_cast<uint8_t>(w));
    j.insert(j.end(), {0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01});
    j.insert(j.end(),
             {0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00});
    return j;
}

struct Decoded {
    int w = 0, h = 0;
    Bytes rgb;
};

Decoded ReadPngFile(const std::string &path)
{
    Decoded d;
    FILE *fp = fopen(path.c_str(), "rb");
    if (!fp) {
        return d;
    }
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        fclose(fp);
        return Decoded();
    }
    png_init_io(png, fp);
    png_read_png(png, info, PNG_TRANSFORM_STRIP_16 | PNG_TRANSFORM_EXPAND, nullptr);
    d.w = png_get_image_width(png, info);
    d.h = png_get_image_height(png, info);
    png_bytep *rows = png_get_rows(png, info);
    for (int y = 0; y < d.h; y++) {
        d.rgb.insert(d.rgb.end(), rows[y], rows[y] + d.w * 3);
    }
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(fp);
    return d;
}

// Share of pixels with this color in a captured or decoded RGB frame
double Fraction(const uint8_t *rgb, int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    size_t n = 0, total = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < total; i++) {
        if (rgb[i * 3] == r && rgb[i * 3 + 1] == g && rgb[i * 3 + 2] == b) {
            n++;
        }
    }
    return total ? double(n) / double(total) : 0.0;
}

double DisplayedFraction(uint8_t r, uint8_t g, uint8_t b)
{
    return Fraction(fake_display_frame(), fake_display_frame_width(), fake_display_frame_height(),
                    r, g, b);
}

// Theoretical Spectra 6 output colors the pipeline writes
const uint8_t kRed[3] = {255, 0, 0};
const uint8_t kBlue[3] = {0, 0, 255};
const uint8_t kWhite[3] = {255, 255, 255};

class ImageFormatsTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        test_board_display_width = 800;
        test_board_display_height = 480;
        test_board_display_type = "spectra6";
        test_display_orientation = DISPLAY_ORIENTATION_LANDSCAPE;
        test_scale_mode = SCALE_MODE_COVER;
        test_background_color = "white";
        test_jpeg_width = 0;
        test_jpeg_height = 0;
        test_jpeg_decode_result = ESP_OK;
        test_jpeg_rgb[0] = 255;
        test_jpeg_rgb[1] = 0;
        test_jpeg_rgb[2] = 0;
        test_jpeg_last_scale = -1;
        fake_display_reset();
        ASSERT_EQ(image_processor_init(), ESP_OK);

        std::string tmpl = ::testing::TempDir() + "image_formats_XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        dir_ = buf.data();
    }

    void TearDown() override
    {
        std::string cmd = "rm -rf '" + dir_ + "'";
        system(cmd.c_str());
    }

    std::string Write(const std::string &name, const Bytes &data)
    {
        std::string path = dir_ + "/" + name;
        FILE *fp = fopen(path.c_str(), "wb");
        if (!data.empty()) {
            fwrite(data.data(), 1, data.size(), fp);
        }
        fclose(fp);
        return path;
    }

    esp_err_t Display(const Bytes &data, image_format_t format)
    {
        return image_processor_process_to_display(data.data(), data.size(), format,
                                                  DITHER_FLOYD_STEINBERG, nullptr);
    }

    std::string dir_;
};

// --- format detection -------------------------------------------------------------

TEST_F(ImageFormatsTest, DetectsFormatsByMagicBytes)
{
    struct Case {
        Bytes data;
        image_format_t format;
    } cases[] = {
        {SolidRgb(2, 2, 1, 2, 3), IMAGE_FORMAT_PNG},
        {{'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0}, IMAGE_FORMAT_BMP},
        {MinimalJpeg(8, 8), IMAGE_FORMAT_JPG},
        {{0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3}, IMAGE_FORMAT_EPD_GZ},
        {{'G', 'I', 'F', '8', '9', 'a', 0, 0}, IMAGE_FORMAT_UNKNOWN},
        // A PNG signature with one byte wrong
        {{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0B}, IMAGE_FORMAT_UNKNOWN},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(image_processor_detect_format_buffer(c.data.data(), c.data.size()), c.format);
        std::string path = Write("detect.bin", c.data);
        EXPECT_EQ(image_processor_detect_format(path.c_str()), c.format);
    }
}

// The buffer check needs the full 8-byte signature; the file check decides
// BMP, JPG and gzip from their first two bytes
TEST_F(ImageFormatsTest, ShortInputs)
{
    const uint8_t jpg[] = {0xFF, 0xD8, 0xFF};
    EXPECT_EQ(image_processor_detect_format_buffer(jpg, sizeof(jpg)), IMAGE_FORMAT_UNKNOWN);
    EXPECT_EQ(image_processor_detect_format(Write("short.jpg", Bytes(jpg, jpg + 3)).c_str()),
              IMAGE_FORMAT_JPG);
    EXPECT_EQ(image_processor_detect_format(Write("one.bin", {0xFF}).c_str()),
              IMAGE_FORMAT_UNKNOWN);
    EXPECT_EQ(image_processor_detect_format(Write("empty.bin", {}).c_str()), IMAGE_FORMAT_UNKNOWN);
    EXPECT_EQ(image_processor_detect_format((dir_ + "/missing").c_str()), IMAGE_FORMAT_UNKNOWN);
    // 4 bytes of PNG signature are not a PNG
    const uint8_t png4[] = {0x89, 'P', 'N', 'G'};
    EXPECT_EQ(image_processor_detect_format(Write("p4", Bytes(png4, png4 + 4)).c_str()),
              IMAGE_FORMAT_UNKNOWN);
}

// --- buffer to display ----------------------------------------------------------------

TEST_F(ImageFormatsTest, BufferInputValidation)
{
    EXPECT_EQ(image_processor_process_to_display(nullptr, 10, IMAGE_FORMAT_PNG,
                                                 DITHER_FLOYD_STEINBERG, nullptr),
              ESP_ERR_INVALID_ARG);
    uint8_t one = 0;
    EXPECT_EQ(image_processor_process_to_display(&one, 0, IMAGE_FORMAT_PNG, DITHER_FLOYD_STEINBERG,
                                                 nullptr),
              ESP_ERR_INVALID_ARG);
    Bytes bmp = {'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(Display(bmp, IMAGE_FORMAT_BMP), ESP_ERR_NOT_SUPPORTED);
    EXPECT_EQ(fake_display_begin_count(), 0);
}

TEST_F(ImageFormatsTest, JpegIsDecodedAndDisplayed)
{
    test_jpeg_width = 400;
    test_jpeg_height = 240;
    ASSERT_EQ(Display(MinimalJpeg(400, 240), IMAGE_FORMAT_JPG), ESP_OK)
        << image_processor_get_last_error();
    EXPECT_TRUE(fake_display_was_shown());
    EXPECT_EQ(test_jpeg_last_scale, 0);  // small enough to decode at full size
    EXPECT_GT(DisplayedFraction(kRed[0], kRed[1], kRed[2]), 0.9);
}

// Without PSRAM there is no room to convert: say so, and leave the panel alone
TEST_F(ImageFormatsTest, WithoutPsramAPictureToConvertIsRefusedWithAReason)
{
    setenv("TEST_NO_PSRAM", "1", 1);
    esp_err_t err = Display(MinimalJpeg(400, 240), IMAGE_FORMAT_JPG);
    unsetenv("TEST_NO_PSRAM");
    EXPECT_EQ(err, ESP_ERR_NOT_SUPPORTED);
    EXPECT_STREQ(image_processor_get_last_error(),
                 "This frame can only show pictures prepared for its screen. Its web page, the ESP "
                 "Frame app and the server do that.");
    EXPECT_EQ(fake_display_begin_count(), 0);
}

// Large JPEGs decode at reduced scale to bound the decoded buffer
TEST_F(ImageFormatsTest, LargeJpegsDecodeScaledDown)
{
    struct Case {
        int w, h, scale;
    } cases[] = {
        {1600, 960, 0},   // exactly twice the panel: full size
        {1700, 900, 1},   // more than twice: 1/2
        {800, 1000, 1},   // taller than twice the panel height: 1/2
        {3300, 2000, 2},  // more than four times: 1/4
    };
    for (const Case &c : cases) {
        fake_display_reset();
        test_jpeg_width = c.w;
        test_jpeg_height = c.h;
        ASSERT_EQ(Display(MinimalJpeg(c.w, c.h), IMAGE_FORMAT_JPG), ESP_OK) << c.w << "x" << c.h;
        EXPECT_EQ(test_jpeg_last_scale, c.scale) << c.w << "x" << c.h;
        EXPECT_GT(DisplayedFraction(kRed[0], kRed[1], kRed[2]), 0.9);
    }
}

// esp_jpeg's info call reads the first SOF0, the decoder the last; a file
// where they disagree is refused
TEST_F(ImageFormatsTest, JpegWhoseHeadersDisagreeIsRefused)
{
    test_jpeg_width = 400;
    test_jpeg_height = 240;
    EXPECT_EQ(Display(MinimalJpeg(400, 241), IMAGE_FORMAT_JPG), ESP_FAIL);
    EXPECT_STREQ(image_processor_get_last_error(), "Invalid JPG header");
    // Not a JPEG frame at all
    EXPECT_EQ(Display(Bytes{0xFF, 0xD8, 0xFF, 0xD9, 0, 0}, IMAGE_FORMAT_JPG), ESP_FAIL);
    EXPECT_FALSE(fake_display_was_shown());
}

TEST_F(ImageFormatsTest, JpegDecodeFailureIsReported)
{
    test_jpeg_width = 400;
    test_jpeg_height = 240;
    test_jpeg_decode_result = ESP_FAIL;
    EXPECT_EQ(Display(MinimalJpeg(400, 240), IMAGE_FORMAT_JPG), ESP_FAIL);
    EXPECT_STREQ(image_processor_get_last_error(), "JPG decoding failed");
    EXPECT_EQ(fake_display_begin_count(), 0);
}

TEST_F(ImageFormatsTest, HugeJpegIsRefusedBeforeDecoding)
{
    test_jpeg_width = 20000;
    test_jpeg_height = 20000;
    EXPECT_EQ(Display(MinimalJpeg(20000, 20000), IMAGE_FORMAT_JPG), ESP_ERR_NO_MEM);
    EXPECT_STREQ(image_processor_get_last_error(), "Image dimensions too large");
    EXPECT_EQ(test_jpeg_last_scale, -1);  // never decoded
}

TEST_F(ImageFormatsTest, PortraitOrientationRotatesJpegsToo)
{
    test_display_orientation = DISPLAY_ORIENTATION_PORTRAIT;
    test_jpeg_width = 240;
    test_jpeg_height = 400;
    ASSERT_EQ(Display(MinimalJpeg(240, 400), IMAGE_FORMAT_JPG), ESP_OK);
    EXPECT_EQ(fake_display_frame_width(), 800);
    EXPECT_GT(DisplayedFraction(kRed[0], kRed[1], kRed[2]), 0.9);
}

// Every PNG layout libpng can hand over streams as RGB
TEST_F(ImageFormatsTest, PngLayoutsStreamAsRgb)
{
    struct Case {
        const char *name;
        Bytes png;
        const uint8_t *expect;
    } cases[] = {
        {"gray8",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY, 8, false, [](int) { return Bytes(64, 255); }),
         kWhite},
        {"gray1",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY, 1, false, [](int) { return Bytes(8, 0xFF); }),
         kWhite},
        {"palette",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_PALETTE, 8, false, [](int) { return Bytes(64, 1); }),
         kBlue},
        {"rgb16",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_RGB, 16, false,
                   [](int) {
                       Bytes row(64 * 6, 0);
                       for (int x = 0; x < 64; x++) {
                           row[x * 6] = row[x * 6 + 1] = 0xFF;  // red, 16 bit
                       }
                       return row;
                   }),
         kRed},
        {"gray_alpha",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY_ALPHA, 8, false,
                   [](int) { return Bytes(128, 255); }),
         kWhite},
        {"rgb_trns",
         EncodeRaw(
             64, 40, PNG_COLOR_TYPE_RGB, 8, false,
             [](int) {
                 Bytes row(64 * 3, 0);
                 for (int x = 0; x < 64; x++) {
                     row[x * 3 + 2] = 255;
                 }
                 return row;
             },
             true),
         kBlue},
    };
    for (const Case &c : cases) {
        SCOPED_TRACE(c.name);
        ASSERT_FALSE(c.png.empty());
        fake_display_reset();
        ASSERT_EQ(Display(c.png, IMAGE_FORMAT_PNG), ESP_OK) << image_processor_get_last_error();
        EXPECT_GT(DisplayedFraction(c.expect[0], c.expect[1], c.expect[2]), 0.9);
    }
}

// Adam7 can't be read a row at a time: the whole image is decoded first
TEST_F(ImageFormatsTest, InterlacedPngTakesTheBufferedDecode)
{
    ASSERT_EQ(Display(SolidRgb(200, 120, 0, 0, 255, true), IMAGE_FORMAT_PNG), ESP_OK)
        << image_processor_get_last_error();
    EXPECT_GT(DisplayedFraction(kBlue[0], kBlue[1], kBlue[2]), 0.9);
}

// The buffered decode converts gray to RGB like the streamed one
TEST_F(ImageFormatsTest, InterlacedGrayscalePngsDecode)
{
    static const uint8_t kBlack[3] = {0, 0, 0};
    struct Case {
        const char *name;
        Bytes png;
        const uint8_t *expect;
    } cases[] = {
        {"gray8 white",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY, 8, true, [](int) { return Bytes(64, 255); }),
         kWhite},
        {"gray8 black",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY, 8, true, [](int) { return Bytes(64, 0); }), kBlack},
        {"gray1",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY, 1, true, [](int) { return Bytes(8, 0xFF); }),
         kWhite},
        {"gray_alpha",
         EncodeRaw(64, 40, PNG_COLOR_TYPE_GRAY_ALPHA, 8, true, [](int) { return Bytes(128, 255); }),
         kWhite},
    };
    for (const Case &c : cases) {
        SCOPED_TRACE(c.name);
        ASSERT_FALSE(c.png.empty());
        fake_display_reset();
        ASSERT_EQ(Display(c.png, IMAGE_FORMAT_PNG), ESP_OK) << image_processor_get_last_error();
        EXPECT_GT(DisplayedFraction(c.expect[0], c.expect[1], c.expect[2]), 0.9);
    }
}

TEST_F(ImageFormatsTest, OversizedPngsAreRefused)
{
    // Streamed: no more than 16384 pixels a side
    EXPECT_EQ(Display(SolidRgb(16385, 1, 0, 0, 0), IMAGE_FORMAT_PNG), ESP_ERR_INVALID_SIZE);
    EXPECT_STREQ(image_processor_get_last_error(), "Image dimensions too large");
    // Buffered (interlaced): no more than 6 MB decoded, checked before decoding
    EXPECT_EQ(Display(SolidRgb(1500, 1500, 0, 0, 0, true), IMAGE_FORMAT_PNG), ESP_ERR_NO_MEM);
    EXPECT_EQ(fake_display_begin_count(), 0);
}

TEST_F(ImageFormatsTest, CorruptPngsFail)
{
    Bytes png = SolidRgb(100, 60, 255, 0, 0);
    Bytes truncated(png.begin(), png.begin() + png.size() / 2);
    EXPECT_EQ(Display(truncated, IMAGE_FORMAT_PNG), ESP_FAIL);
    Bytes bad_header = png;
    bad_header[20] ^= 0xFF;  // inside IHDR: CRC mismatch
    EXPECT_EQ(Display(bad_header, IMAGE_FORMAT_PNG), ESP_FAIL);
    EXPECT_STREQ(image_processor_get_last_error(), "PNG decoding error");

    Bytes interlaced = SolidRgb(100, 60, 255, 0, 0, true);
    Bytes cut(interlaced.begin(), interlaced.begin() + interlaced.size() - 30);
    EXPECT_EQ(Display(cut, IMAGE_FORMAT_PNG), ESP_FAIL);
}

// The pipeline keeps working on the reloaded palette
TEST_F(ImageFormatsTest, ReloadPaletteKeepsTheOutputColors)
{
    ASSERT_EQ(image_processor_reload_palette(), ESP_OK);
    ASSERT_EQ(Display(SolidRgb(100, 60, 0, 0, 255), IMAGE_FORMAT_PNG), ESP_OK);
    EXPECT_GT(DisplayedFraction(kBlue[0], kBlue[1], kBlue[2]), 0.9);
}

// --- file to display ------------------------------------------------------------------

TEST_F(ImageFormatsTest, PngFileDisplayEdgeCases)
{
    EXPECT_EQ(
        image_processor_process_or_display_png(nullptr, DITHER_FLOYD_STEINBERG, nullptr, false),
        ESP_ERR_INVALID_ARG);
    EXPECT_EQ(image_processor_process_or_display_png((dir_ + "/missing.png").c_str(),
                                                     DITHER_FLOYD_STEINBERG, nullptr, false),
              ESP_FAIL);
    EXPECT_EQ(image_processor_process_or_display_png(Write("empty.png", {}).c_str(),
                                                     DITHER_FLOYD_STEINBERG, nullptr, false),
              ESP_FAIL);
}

// A source that needs processing is read into RAM; with release_source the
// file goes as soon as that copy exists (MemFS keeps it in PSRAM)
TEST_F(ImageFormatsTest, ReleasedSourceIsRemovedOnceRead)
{
    std::string kept = Write("kept.png", SolidRgb(100, 60, 255, 0, 0));
    ASSERT_EQ(image_processor_process_or_display_png(kept.c_str(), DITHER_STUCKI, nullptr, false),
              ESP_OK);
    EXPECT_EQ(access(kept.c_str(), F_OK), 0);

    std::string released = Write("released.png", SolidRgb(100, 60, 255, 0, 0));
    ASSERT_EQ(
        image_processor_process_or_display_png(released.c_str(), DITHER_BURKES, nullptr, true),
        ESP_OK);
    EXPECT_NE(access(released.c_str(), F_OK), 0);
    EXPECT_GT(DisplayedFraction(kRed[0], kRed[1], kRed[2]), 0.9);
}

// --- file to file ---------------------------------------------------------------------

TEST_F(ImageFormatsTest, ProcessWritesAPanelSizedPalettePng)
{
    std::string in = Write("in.png", SolidRgb(400, 240, 255, 0, 0));
    std::string out = dir_ + "/out.png";
    ASSERT_EQ(image_processor_process(in.c_str(), out.c_str(), DITHER_SIERRA), ESP_OK)
        << image_processor_get_last_error();
    Decoded d = ReadPngFile(out);
    ASSERT_EQ(d.w, 800);
    ASSERT_EQ(d.h, 480);
    EXPECT_GT(Fraction(d.rgb.data(), d.w, d.h, kRed[0], kRed[1], kRed[2]), 0.9);
}

// Rotated output can't stream into a PNG written top to bottom: the source
// is decoded whole first
TEST_F(ImageFormatsTest, ProcessRotatedTakesTheBufferedDecode)
{
    test_display_orientation = DISPLAY_ORIENTATION_PORTRAIT;
    std::string in = Write("in.png", SolidRgb(240, 400, 0, 0, 255));
    std::string out = dir_ + "/out.png";
    ASSERT_EQ(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_OK);
    Decoded d = ReadPngFile(out);
    ASSERT_EQ(d.w, 800);
    ASSERT_EQ(d.h, 480);
    EXPECT_GT(Fraction(d.rgb.data(), d.w, d.h, kBlue[0], kBlue[1], kBlue[2]), 0.9);
}

TEST_F(ImageFormatsTest, ProcessJpegFile)
{
    test_jpeg_width = 400;
    test_jpeg_height = 240;
    std::string in = Write("in.jpg", MinimalJpeg(400, 240));
    std::string out = dir_ + "/out.png";
    ASSERT_EQ(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_OK);
    Decoded d = ReadPngFile(out);
    EXPECT_GT(Fraction(d.rgb.data(), d.w, d.h, kRed[0], kRed[1], kRed[2]), 0.9);
}

TEST_F(ImageFormatsTest, ProcessRefusesWhatItCannotRead)
{
    std::string out = dir_ + "/out.png";
    EXPECT_EQ(
        image_processor_process((dir_ + "/missing").c_str(), out.c_str(), DITHER_FLOYD_STEINBERG),
        ESP_FAIL);
    std::string bmp = Write("in.bmp", {'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0});
    EXPECT_EQ(image_processor_process(bmp.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_FAIL);
    EXPECT_NE(access(out.c_str(), F_OK), 0);
}

// A failed run leaves no half-written output behind
TEST_F(ImageFormatsTest, ProcessFailureRemovesTheOutput)
{
    Bytes png = SolidRgb(400, 240, 255, 0, 0);
    Bytes truncated(png.begin(), png.begin() + png.size() / 2);
    std::string in = Write("bad.png", truncated);
    std::string out = dir_ + "/out.png";
    EXPECT_NE(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_OK);
    EXPECT_NE(access(out.c_str(), F_OK), 0);

    // The rotated (buffered) path too
    test_display_orientation = DISPLAY_ORIENTATION_PORTRAIT;
    EXPECT_NE(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_OK);
    EXPECT_NE(access(out.c_str(), F_OK), 0);

    // Undecodable JPEG
    std::string jpg = Write("bad.jpg", MinimalJpeg(400, 240));
    EXPECT_EQ(image_processor_process(jpg.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_FAIL);
    EXPECT_NE(access(out.c_str(), F_OK), 0);
}

TEST_F(ImageFormatsTest, ProcessReportsAnUnwritableOutput)
{
    std::string in = Write("in.png", SolidRgb(40, 24, 255, 0, 0));
    std::string out = dir_ + "/no/such/dir/out.png";
    EXPECT_EQ(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_FAIL);
    test_display_orientation = DISPLAY_ORIENTATION_PORTRAIT;
    EXPECT_EQ(image_processor_process(in.c_str(), out.c_str(), DITHER_FLOYD_STEINBERG), ESP_FAIL);
}

}  // namespace
