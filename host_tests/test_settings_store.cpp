// Settings stored in NVS outside config_manager: image processing settings
// (processing_settings.c), the color palette calibration (color_palette.c)
// and the periodic task bookkeeping (periodic_tasks.c), against the
// in-memory NVS. Includes the JSON round trips the HTTP API and the image
// server's config push go through.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "fake_nvs.h"
#include "nvs.h"

extern "C" {
#include "cJSON.h"
#include "color_palette.h"
#include "config.h"
#include "esp_timer.h"
#include "periodic_tasks.h"
#include "processing_settings.h"
}

// board_hal.h stub values (color_palette.c reads the display type)
extern "C" {
int test_board_display_width = 800;
int test_board_display_height = 480;
const char *test_board_display_type = "spectra6";
}

namespace
{

const std::string NS = NVS_NAMESPACE;

cJSON *Parse(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    EXPECT_NE(root, nullptr) << json;
    return root;
}

// --- processing settings ------------------------------------------------------

class ProcessingSettingsTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
    }

    static processing_settings_t Defaults()
    {
        processing_settings_t s;
        memset(&s, 0, sizeof(s));
        processing_settings_get_defaults(&s);
        return s;
    }
};

// The frame's defaults are epaper-image-convert's presets: balanced on a color
// panel, grayscale on a grayscale one. The fixture is the contract between the
// two; webapp/src/test/processingPresets.test.js checks the library against it.
std::string ReadFixture(const char *name)
{
    std::string path = __FILE__;
    path = path.substr(0, path.find_last_of('/')) + "/fixtures/" + name;
    std::ifstream in(path);
    EXPECT_TRUE(in.good()) << path;
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

TEST_F(ProcessingSettingsTest, DefaultsAreTheLibrarysPresetForThePanel)
{
    cJSON *presets = Parse(ReadFixture("processing_presets.json").c_str());
    const char *saved_type = test_board_display_type;
    for (auto [display_type, preset_name] : std::vector<std::pair<const char *, const char *>>{
             {"spectra6", "balanced"}, {"gc16", "grayscale"}, {"gc4", "grayscale"}}) {
        SCOPED_TRACE(display_type);
        test_board_display_type = display_type;
        processing_settings_t s = Defaults();
        char *json = processing_settings_to_json(&s);
        cJSON *got = Parse(json);
        const cJSON *want = cJSON_GetObjectItem(presets, preset_name);
        ASSERT_NE(want, nullptr) << preset_name;
        const cJSON *field = nullptr;
        cJSON_ArrayForEach(field, want)
        {
            SCOPED_TRACE(field->string);
            const cJSON *have = cJSON_GetObjectItem(got, field->string);
            ASSERT_NE(have, nullptr);
            if (cJSON_IsNumber(field)) {
                EXPECT_NEAR(have->valuedouble, field->valuedouble, 1e-6);
            } else if (cJSON_IsString(field)) {
                EXPECT_STREQ(have->valuestring, field->valuestring);
            } else {
                EXPECT_EQ(cJSON_IsTrue(have), cJSON_IsTrue(field));
            }
        }
        // Layout isn't part of a preset
        EXPECT_STREQ(s.scale_mode, "cover");
        EXPECT_STREQ(s.background_color, "white");
        cJSON_Delete(got);
        free(json);
    }
    test_board_display_type = saved_type;
    cJSON_Delete(presets);
    EXPECT_EQ(processing_settings_init(), ESP_OK);
}

TEST_F(ProcessingSettingsTest, SaveThenLoadRoundTripsEveryFieldExactly)
{
    processing_settings_t s = Defaults();
    s.exposure = 1.2345678f;
    s.saturation = 0.1f;
    strcpy(s.tone_mode, "scurve");
    s.contrast = 1.75f;
    s.strength = 0.333333f;
    s.shadow_boost = 0.05f;
    s.highlight_compress = 1e-7f;
    s.midpoint = 0.42f;
    strcpy(s.color_method, "lab");
    strcpy(s.dither_algorithm, "stucki");
    s.compress_dynamic_range = false;
    strcpy(s.scale_mode, "fit");
    strcpy(s.background_color, "black");
    ASSERT_EQ(processing_settings_save(&s), ESP_OK);

    processing_settings_t loaded;
    memset(&loaded, 0x55, sizeof(loaded));
    ASSERT_EQ(processing_settings_load(&loaded), ESP_OK);
    // Floats are stored as their bit patterns: no rounding on the way back
    EXPECT_EQ(memcmp(&loaded.exposure, &s.exposure, sizeof(float)), 0);
    EXPECT_EQ(memcmp(&loaded.highlight_compress, &s.highlight_compress, sizeof(float)), 0);
    EXPECT_EQ(loaded.saturation, s.saturation);
    EXPECT_STREQ(loaded.tone_mode, "scurve");
    EXPECT_EQ(loaded.contrast, s.contrast);
    EXPECT_EQ(loaded.strength, s.strength);
    EXPECT_EQ(loaded.shadow_boost, s.shadow_boost);
    EXPECT_EQ(loaded.midpoint, s.midpoint);
    EXPECT_STREQ(loaded.color_method, "lab");
    EXPECT_STREQ(loaded.dither_algorithm, "stucki");
    EXPECT_FALSE(loaded.compress_dynamic_range);
    EXPECT_STREQ(loaded.scale_mode, "fit");
    EXPECT_STREQ(loaded.background_color, "black");
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

TEST_F(ProcessingSettingsTest, LoadFillsMissingKeysWithDefaults)
{
    fake_nvs_put_u32(NS, "proc_exp", 0x40000000u);  // 2.0f
    fake_nvs_put_str(NS, "proc_dith", "burkes");
    processing_settings_t s;
    memset(&s, 0x55, sizeof(s));
    ASSERT_EQ(processing_settings_load(&s), ESP_OK);
    EXPECT_FLOAT_EQ(s.exposure, 2.0f);
    EXPECT_STREQ(s.dither_algorithm, "burkes");
    EXPECT_FLOAT_EQ(s.saturation, 1.0f);
    EXPECT_STREQ(s.tone_mode, "contrast");
    EXPECT_TRUE(s.compress_dynamic_range);
}

TEST_F(ProcessingSettingsTest, LoadWithoutNamespaceReportsErrorAndGivesDefaults)
{
    processing_settings_t s;
    memset(&s, 0x55, sizeof(s));
    EXPECT_EQ(processing_settings_load(&s), ESP_ERR_NVS_NOT_FOUND);
    EXPECT_STREQ(s.tone_mode, "contrast");
    EXPECT_FLOAT_EQ(s.exposure, 1.0f);
}

TEST_F(ProcessingSettingsTest, SaveReportsNvsFailures)
{
    processing_settings_t s = Defaults();
    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_EQ(processing_settings_save(&s), ESP_ERR_NVS_NOT_INITIALIZED);
    fake_nvs_fail_open(ESP_OK);
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(processing_settings_save(&s), ESP_FAIL);
    fake_nvs_fail_commit(ESP_OK);
}

TEST_F(ProcessingSettingsTest, DitherAlgorithmNameSelectsTheKernel)
{
    struct Case {
        const char *name;
        dither_algorithm_t algo;
    } cases[] = {
        {"stucki", DITHER_STUCKI},          {"burkes", DITHER_BURKES},
        {"sierra", DITHER_SIERRA},          {"floyd-steinberg", DITHER_FLOYD_STEINBERG},
        {"Stucki", DITHER_FLOYD_STEINBERG}, {"", DITHER_FLOYD_STEINBERG},
    };
    for (const Case &c : cases) {
        fake_nvs_put_str(NS, "proc_dith", c.name);
        EXPECT_EQ(processing_settings_get_dithering_algorithm(), c.algo) << c.name;
    }
    // Nothing stored at all: Floyd-Steinberg
    fake_nvs_reset();
    EXPECT_EQ(processing_settings_get_dithering_algorithm(), DITHER_FLOYD_STEINBERG);
}

TEST_F(ProcessingSettingsTest, ScaleModeAndBackgroundComeFromStoredSettings)
{
    EXPECT_EQ(processing_settings_get_scale_mode(), SCALE_MODE_COVER);
    char bg[16];
    processing_settings_get_background_color(bg, sizeof(bg));
    EXPECT_STREQ(bg, "white");

    fake_nvs_put_str(NS, "proc_smode", "fit");
    fake_nvs_put_str(NS, "proc_bgcol", "black");
    EXPECT_EQ(processing_settings_get_scale_mode(), SCALE_MODE_FIT);
    processing_settings_get_background_color(bg, sizeof(bg));
    EXPECT_STREQ(bg, "black");

    fake_nvs_put_str(NS, "proc_smode", "stretch");
    EXPECT_EQ(processing_settings_get_scale_mode(), SCALE_MODE_COVER);

    char tiny[3];
    processing_settings_get_background_color(tiny, sizeof(tiny));
    EXPECT_STREQ(tiny, "bl");
}

TEST_F(ProcessingSettingsTest, FromJsonAppliesOnlyWellTypedFields)
{
    processing_settings_t s = Defaults();
    cJSON *json = Parse(R"({
        "exposure": 1.5, "saturation": "high", "toneMode": "scurve", "contrast": 2,
        "strength": 0.9, "shadowBoost": 0.2, "highlightCompress": 0.3, "midpoint": 0.6,
        "colorMethod": 7, "compressDynamicRange": 0, "ditherAlgorithm": "sierra"
    })");
    processing_settings_from_json(json, &s);
    cJSON_Delete(json);
    EXPECT_FLOAT_EQ(s.exposure, 1.5f);
    EXPECT_FLOAT_EQ(s.saturation, 1.0f);  // a string: ignored
    EXPECT_STREQ(s.tone_mode, "scurve");
    EXPECT_FLOAT_EQ(s.contrast, 2.0f);
    EXPECT_FLOAT_EQ(s.strength, 0.9f);
    EXPECT_FLOAT_EQ(s.shadow_boost, 0.2f);
    EXPECT_FLOAT_EQ(s.highlight_compress, 0.3f);
    EXPECT_FLOAT_EQ(s.midpoint, 0.6f);
    EXPECT_STREQ(s.color_method, "rgb");    // a number: ignored
    EXPECT_TRUE(s.compress_dynamic_range);  // 0 is not a bool
    EXPECT_STREQ(s.dither_algorithm, "sierra");
}

TEST_F(ProcessingSettingsTest, FromJsonAllowlistsScaleModeAndBackground)
{
    struct Case {
        const char *json;
        const char *scale_mode;
        const char *background;
    } cases[] = {
        {R"({"scaleMode":"fit","backgroundColor":"black"})", "fit", "black"},
        {R"({"scaleMode":"cover","backgroundColor":"white"})", "cover", "white"},
        {R"({"scaleMode":"stretch","backgroundColor":"red"})", "cover", "white"},
        {R"({"scaleMode":"FIT","backgroundColor":"Black"})", "cover", "white"},
        {R"({"scaleMode":1,"backgroundColor":null})", "cover", "white"},
    };
    for (const Case &c : cases) {
        processing_settings_t s = Defaults();
        cJSON *json = Parse(c.json);
        processing_settings_from_json(json, &s);
        cJSON_Delete(json);
        EXPECT_STREQ(s.scale_mode, c.scale_mode) << c.json;
        EXPECT_STREQ(s.background_color, c.background) << c.json;
    }
}

TEST_F(ProcessingSettingsTest, ToJsonFromJsonRoundTrips)
{
    processing_settings_t s = Defaults();
    s.exposure = 1.25f;
    strcpy(s.tone_mode, "scurve");
    strcpy(s.color_method, "lab");
    strcpy(s.dither_algorithm, "burkes");
    s.compress_dynamic_range = false;
    strcpy(s.scale_mode, "fit");
    strcpy(s.background_color, "black");

    char *text = processing_settings_to_json(&s);
    ASSERT_NE(text, nullptr);
    cJSON *json = Parse(text);
    // The keys the web UI and the image server use
    for (const char *key :
         {"exposure", "saturation", "toneMode", "contrast", "strength", "shadowBoost",
          "highlightCompress", "midpoint", "colorMethod", "ditherAlgorithm", "compressDynamicRange",
          "scaleMode", "backgroundColor"}) {
        EXPECT_NE(cJSON_GetObjectItem(json, key), nullptr) << key;
    }
    processing_settings_t back = Defaults();
    processing_settings_from_json(json, &back);
    cJSON_Delete(json);
    free(text);
    EXPECT_FLOAT_EQ(back.exposure, 1.25f);
    EXPECT_STREQ(back.tone_mode, "scurve");
    EXPECT_STREQ(back.color_method, "lab");
    EXPECT_STREQ(back.dither_algorithm, "burkes");
    EXPECT_FALSE(back.compress_dynamic_range);
    EXPECT_STREQ(back.scale_mode, "fit");
    EXPECT_STREQ(back.background_color, "black");
}

// The callers (the settings handler, the config push) start from
// processing_settings_get_defaults() on an uninitialized stack struct, so the
// defaults must terminate every field, and an over-long string (which can't
// be a valid name) is ignored rather than stored without its NUL.
TEST_F(ProcessingSettingsTest, DefaultsTerminateEveryStringOnADirtyStruct)
{
    processing_settings_t s;
    memset(&s, 0xAA, sizeof(s));
    processing_settings_get_defaults(&s);
    EXPECT_STREQ(s.tone_mode, "contrast");
    EXPECT_STREQ(s.dither_algorithm, "floyd-steinberg");
    EXPECT_STREQ(s.scale_mode, "cover");
    EXPECT_STREQ(s.background_color, "white");
    EXPECT_NE(memchr(s.color_method, '\0', sizeof(s.color_method)), nullptr);
}

TEST_F(ProcessingSettingsTest, FromJsonIgnoresOverlongStrings)
{
    processing_settings_t s;
    memset(&s, 0xAA, sizeof(s));
    processing_settings_get_defaults(&s);

    cJSON *json =
        Parse(R"({"toneMode":"abcdefghijklmnopqrstuvwxyz","colorMethod":"abcdefghij",)"
              R"("ditherAlgorithm":"abcdefghijklmnopqrstuvwxyz","scaleMode":"abcdefghij",)"
              R"("backgroundColor":"abcdefghijklmnop"})");
    processing_settings_from_json(json, &s);
    cJSON_Delete(json);
    EXPECT_STREQ(s.tone_mode, "contrast");
    EXPECT_STREQ(s.dither_algorithm, "floyd-steinberg");
    EXPECT_STREQ(s.scale_mode, "cover");
    EXPECT_STREQ(s.background_color, "white");
    EXPECT_NE(memchr(s.color_method, '\0', sizeof(s.color_method)), nullptr);
    EXPECT_LT(strlen(s.color_method), 4u);
}

TEST_F(ProcessingSettingsTest, FromJsonTakesAStringThatExactlyFills)
{
    processing_settings_t s;
    memset(&s, 0xAA, sizeof(s));
    processing_settings_get_defaults(&s);

    cJSON *json = Parse(R"({"toneMode":"abcdefghijklmno","colorMethod":"abcdefg"})");
    processing_settings_from_json(json, &s);
    cJSON_Delete(json);
    EXPECT_STREQ(s.tone_mode, "abcdefghijklmno");
    EXPECT_STREQ(s.color_method, "abcdefg");
}

// --- color palette --------------------------------------------------------------

bool SameColor(const color_rgb_t &a, const color_rgb_t &b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// Field by field: the struct has padding between the colors and the floats
bool SamePalette(const color_palette_t &a, const color_palette_t &b)
{
    return SameColor(a.black, b.black) && SameColor(a.white, b.white) &&
           SameColor(a.yellow, b.yellow) && SameColor(a.red, b.red) && SameColor(a.blue, b.blue) &&
           SameColor(a.green, b.green) && a.gray_black_y == b.gray_black_y &&
           a.gray_white_y == b.gray_white_y && a.gray_gamma == b.gray_gamma;
}

class ColorPaletteTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        test_board_display_type = "spectra6";
    }
};

TEST_F(ColorPaletteTest, LoadWithoutSavedPaletteGivesDefaults)
{
    color_palette_t p, d;
    color_palette_get_defaults(&d);
    memset(&p, 0, sizeof(p));
    EXPECT_EQ(color_palette_load(&p), ESP_OK);  // namespace missing
    EXPECT_TRUE(SamePalette(p, d));

    fake_nvs_put_str(NS, "other", "x");  // namespace present, key missing
    memset(&p, 0, sizeof(p));
    EXPECT_EQ(color_palette_load(&p), ESP_OK);
    EXPECT_TRUE(SamePalette(p, d));
    EXPECT_EQ(color_palette_init(), ESP_OK);
}

TEST_F(ColorPaletteTest, SaveThenLoadRoundTrips)
{
    color_palette_t p;
    color_palette_get_defaults(&p);
    p.red = {200, 10, 20};
    p.gray_gamma = 1.1f;
    ASSERT_EQ(color_palette_save(&p), ESP_OK);
    color_palette_t back;
    ASSERT_EQ(color_palette_load(&back), ESP_OK);
    EXPECT_TRUE(SamePalette(back, p));
}

// A palette saved before the grayscale fields existed is a shorter blob: its
// colors load and the grayscale calibration keeps its defaults
TEST_F(ColorPaletteTest, ShorterLegacyBlobKeepsGrayDefaults)
{
    std::vector<uint8_t> legacy(6 * 3);
    for (size_t i = 0; i < legacy.size(); i++) {
        legacy[i] = static_cast<uint8_t>(i + 1);
    }
    fake_nvs_put_blob(NS, "palette", legacy);
    color_palette_t p;
    ASSERT_EQ(color_palette_load(&p), ESP_OK);
    EXPECT_EQ(p.black.r, 1);
    EXPECT_EQ(p.green.b, 18);
    EXPECT_FLOAT_EQ(p.gray_black_y, 0.009f);
    EXPECT_FLOAT_EQ(p.gray_white_y, 0.65f);
    EXPECT_FLOAT_EQ(p.gray_gamma, 1.42f);
}

TEST_F(ColorPaletteTest, OversizedBlobFallsBackToDefaults)
{
    fake_nvs_put_blob(NS, "palette", std::vector<uint8_t>(sizeof(color_palette_t) + 4, 0x11));
    color_palette_t p, d;
    color_palette_get_defaults(&d);
    ASSERT_EQ(color_palette_load(&p), ESP_OK);
    EXPECT_TRUE(SamePalette(p, d));
}

TEST_F(ColorPaletteTest, SaveReportsNvsFailures)
{
    color_palette_t p;
    color_palette_get_defaults(&p);
    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_EQ(color_palette_save(&p), ESP_ERR_NVS_NOT_INITIALIZED);
    fake_nvs_fail_open(ESP_OK);
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(color_palette_save(&p), ESP_FAIL);
    fake_nvs_fail_commit(ESP_OK);
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

TEST_F(ColorPaletteTest, ColorPanelJsonListsTheSixColors)
{
    color_palette_t p;
    color_palette_get_defaults(&p);
    char *text = color_palette_to_json(&p);
    ASSERT_NE(text, nullptr);
    cJSON *json = Parse(text);
    free(text);
    cJSON *red = cJSON_GetObjectItem(json, "red");
    ASSERT_NE(red, nullptr);
    EXPECT_EQ(cJSON_GetObjectItem(red, "r")->valueint, 135);
    EXPECT_EQ(cJSON_GetObjectItem(red, "g")->valueint, 19);
    for (const char *c : {"black", "white", "yellow", "blue", "green"}) {
        EXPECT_NE(cJSON_GetObjectItem(json, c), nullptr) << c;
    }
    EXPECT_EQ(cJSON_GetObjectItem(json, "gamma"), nullptr);
    cJSON_Delete(json);
}

// PicPak: blue and green stay equal to black, so no client ever picks them
TEST_F(ColorPaletteTest, FourColorPanelReportsBlueAndGreenAsBlack)
{
    test_board_display_type = "bwry";
    color_palette_t p;
    color_palette_get_defaults(&p);
    EXPECT_TRUE(SameColor(p.red, {164, 63, 55}));
    EXPECT_TRUE(SameColor(p.blue, p.black));
    EXPECT_TRUE(SameColor(p.green, p.black));

    cJSON *json = Parse(R"({"black": {"r": 30}, "blue": {"b": 200}, "green": {"g": 200}})");
    color_palette_from_json(json, &p);
    cJSON_Delete(json);
    EXPECT_TRUE(SameColor(p.black, {30, 20, 18}));
    EXPECT_TRUE(SameColor(p.blue, p.black));
    EXPECT_TRUE(SameColor(p.green, p.black));

    p.blue = {5, 64, 158};  // as an earlier 6-color palette left it
    ASSERT_EQ(color_palette_save(&p), ESP_OK);
    ASSERT_EQ(color_palette_load(&p), ESP_OK);
    EXPECT_TRUE(SameColor(p.blue, p.black));
}

TEST_F(ColorPaletteTest, GrayscalePanelJsonReportsLuminanceCalibration)
{
    for (const char *type : {"gc16", "gc4"}) {
        test_board_display_type = type;
        color_palette_t p;
        color_palette_get_defaults(&p);
        char *text = color_palette_to_json(&p);
        cJSON *json = Parse(text);
        free(text);
        EXPECT_NEAR(cJSON_GetObjectItem(json, "black_y")->valuedouble, 0.009, 1e-6) << type;
        EXPECT_NEAR(cJSON_GetObjectItem(json, "white_y")->valuedouble, 0.65, 1e-6) << type;
        EXPECT_NEAR(cJSON_GetObjectItem(json, "gamma")->valuedouble, 1.42, 1e-6) << type;
        EXPECT_EQ(cJSON_GetObjectItem(json, "red"), nullptr) << type;
        cJSON_Delete(json);
    }
}

TEST_F(ColorPaletteTest, FromJsonUpdatesOnlyGivenComponents)
{
    color_palette_t p;
    color_palette_get_defaults(&p);
    cJSON *json = Parse(R"({
        "red": {"r": 250, "g": "x"}, "blue": {"b": 99}, "white": 5,
        "black_y": 0.02, "white_y": "bright", "gamma": 1
    })");
    color_palette_from_json(json, &p);
    cJSON_Delete(json);
    EXPECT_EQ(p.red.r, 250);
    EXPECT_EQ(p.red.g, 19);  // not a number: kept
    EXPECT_EQ(p.blue.b, 99);
    EXPECT_EQ(p.blue.r, 5);
    EXPECT_EQ(p.white.r, 190);  // not an object: no components found
    EXPECT_FLOAT_EQ(p.gray_black_y, 0.02f);
    EXPECT_FLOAT_EQ(p.gray_white_y, 0.65f);
    EXPECT_FLOAT_EQ(p.gray_gamma, 1.0f);
}

TEST_F(ColorPaletteTest, JsonRoundTripPreservesColors)
{
    color_palette_t p;
    color_palette_get_defaults(&p);
    p.yellow = {1, 2, 3};
    p.green = {255, 0, 128};
    char *text = color_palette_to_json(&p);
    cJSON *json = Parse(text);
    free(text);
    color_palette_t back;
    memset(&back, 0, sizeof(back));
    color_palette_from_json(json, &back);
    cJSON_Delete(json);
    back.gray_black_y = p.gray_black_y;  // a color panel's JSON carries no gray calibration
    back.gray_white_y = p.gray_white_y;
    back.gray_gamma = p.gray_gamma;
    EXPECT_TRUE(SamePalette(back, p));
}

// --- periodic tasks ---------------------------------------------------------------

int g_task_runs = 0;
esp_err_t g_task_result = ESP_OK;

esp_err_t CountingTask(void)
{
    g_task_runs++;
    return g_task_result;
}

int g_other_runs = 0;
esp_err_t OtherTask(void)
{
    g_other_runs++;
    return ESP_OK;
}

const char *kPeriodicNs = "periodic";

class PeriodicTasksTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        test_esp_timer_create_result = ESP_OK;
        test_esp_timer_start_result = ESP_OK;
        ASSERT_EQ(periodic_tasks_init(), ESP_OK);
        g_task_runs = 0;
        g_other_runs = 0;
        g_task_result = ESP_OK;
    }

    static int64_t Now()
    {
        return static_cast<int64_t>(time(nullptr));
    }
};

TEST_F(PeriodicTasksTest, InitStartsAnHourlyCheckTimer)
{
    EXPECT_EQ(test_esp_timer_last_period_us, 3600ULL * 1000 * 1000);
    ASSERT_NE(test_esp_timer_last_callback, nullptr);

    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 60), ESP_OK);
    test_esp_timer_last_callback(nullptr);  // the timer firing runs the check
    EXPECT_EQ(g_task_runs, 1);
}

TEST_F(PeriodicTasksTest, InitReportsTimerFailures)
{
    test_esp_timer_create_result = ESP_ERR_NO_MEM;
    EXPECT_EQ(periodic_tasks_init(), ESP_ERR_NO_MEM);
    test_esp_timer_create_result = ESP_OK;
    test_esp_timer_start_result = ESP_ERR_INVALID_STATE;
    EXPECT_EQ(periodic_tasks_init(), ESP_ERR_INVALID_STATE);
    test_esp_timer_start_result = ESP_OK;
}

TEST_F(PeriodicTasksTest, RegisterValidatesAndUpdatesInPlace)
{
    EXPECT_EQ(periodic_tasks_register(nullptr, CountingTask, 60), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_register("t", nullptr, 60), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_register(std::string(32, 'n').c_str(), CountingTask, 60),
              ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_register(std::string(31, 'n').c_str(), CountingTask, 60), ESP_OK);

    // Registering the same name again replaces its callback and interval
    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 60), ESP_OK);
    ASSERT_EQ(periodic_tasks_register("t", OtherTask, 60), ESP_OK);
    periodic_tasks_check_and_run();
    EXPECT_EQ(g_other_runs, 1);
}

TEST_F(PeriodicTasksTest, RegisterRefusesMoreThanSixteenTasks)
{
    for (int i = 0; i < 16; i++) {
        ASSERT_EQ(periodic_tasks_register(("task" + std::to_string(i)).c_str(), CountingTask, 60),
                  ESP_OK);
    }
    EXPECT_EQ(periodic_tasks_register("one-more", CountingTask, 60), ESP_ERR_NO_MEM);
}

TEST_F(PeriodicTasksTest, NeverRunTaskIsDue)
{
    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 3600), ESP_OK);
    EXPECT_TRUE(periodic_tasks_should_run("t"));  // no namespace yet
    fake_nvs_put_i64(kPeriodicNs, "other", 1);
    EXPECT_TRUE(periodic_tasks_should_run("t"));  // namespace, no record
    EXPECT_FALSE(periodic_tasks_should_run("unregistered"));
    EXPECT_FALSE(periodic_tasks_should_run(nullptr));
}

TEST_F(PeriodicTasksTest, DueOnceTheIntervalHasPassed)
{
    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 3600), ESP_OK);
    fake_nvs_put_i64(kPeriodicNs, "t", Now() - 3000);
    EXPECT_FALSE(periodic_tasks_should_run("t"));
    fake_nvs_put_i64(kPeriodicNs, "t", Now() - 3601);
    EXPECT_TRUE(periodic_tasks_should_run("t"));
}

TEST_F(PeriodicTasksTest, SuccessfulRunIsRecordedFailedRunIsRetried)
{
    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 3600), ESP_OK);
    g_task_result = ESP_FAIL;
    periodic_tasks_check_and_run();
    EXPECT_EQ(g_task_runs, 1);
    EXPECT_FALSE(fake_nvs_has(kPeriodicNs, "t"));
    periodic_tasks_check_and_run();
    EXPECT_EQ(g_task_runs, 2);

    g_task_result = ESP_OK;
    int64_t before = Now();
    periodic_tasks_check_and_run();
    EXPECT_EQ(g_task_runs, 3);
    int64_t last = 0;
    ASSERT_EQ(periodic_tasks_get_last_run("t", &last), ESP_OK);
    EXPECT_GE(last, before);

    periodic_tasks_check_and_run();  // just ran: not due
    EXPECT_EQ(g_task_runs, 3);
}

TEST_F(PeriodicTasksTest, ForceRunClearsTheRecord)
{
    ASSERT_EQ(periodic_tasks_register("t", CountingTask, 3600), ESP_OK);
    ASSERT_EQ(periodic_tasks_update_last_run("t"), ESP_OK);
    EXPECT_FALSE(periodic_tasks_should_run("t"));
    ASSERT_EQ(periodic_tasks_force_run("t"), ESP_OK);
    EXPECT_TRUE(periodic_tasks_should_run("t"));
    // Forcing a task with no record is fine too
    EXPECT_EQ(periodic_tasks_force_run("never-ran"), ESP_OK);
}

TEST_F(PeriodicTasksTest, BookkeepingReportsNvsErrors)
{
    int64_t last = 99;
    EXPECT_EQ(periodic_tasks_get_last_run(nullptr, &last), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_get_last_run("t", nullptr), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_get_last_run("t", &last), ESP_ERR_NVS_NOT_FOUND);
    EXPECT_EQ(last, 0);
    EXPECT_EQ(periodic_tasks_update_last_run(nullptr), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(periodic_tasks_force_run(nullptr), ESP_ERR_INVALID_ARG);

    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_EQ(periodic_tasks_update_last_run("t"), ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_EQ(periodic_tasks_force_run("t"), ESP_ERR_NVS_NOT_INITIALIZED);
    fake_nvs_fail_open(ESP_OK);

    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(periodic_tasks_update_last_run("t"), ESP_FAIL);
    EXPECT_EQ(periodic_tasks_force_run("t"), ESP_FAIL);
    fake_nvs_fail_commit(ESP_OK);

    // A name too long for an NVS key can't be recorded
    std::string long_name(20, 'k');
    EXPECT_EQ(periodic_tasks_update_last_run(long_name.c_str()), ESP_ERR_NVS_KEY_TOO_LONG);
}

}  // namespace
