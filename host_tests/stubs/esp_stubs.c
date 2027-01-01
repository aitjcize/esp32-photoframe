// Host-test stub implementations for the ESP-IDF symbols image_processor.c
// links against.
#include <stddef.h>

#include "board_hal.h"
#include "color_palette.h"
#include "esp_err.h"
#include "jpeg_decoder.h"

int test_board_display_width = 800;
int test_board_display_height = 480;
const char *test_board_display_type = "spectra6";

// color_palette normally loads calibration from NVS; on host, always report
// the firmware defaults (mirrors color_palette_get_defaults, whose real
// implementation drags in NVS). A test can measure another black and white.
color_rgb_t test_palette_black = {2, 2, 2};
color_rgb_t test_palette_white = {190, 200, 200};

esp_err_t color_palette_load(color_palette_t *palette)
{
    palette->black = test_palette_black;
    palette->white = test_palette_white;
    palette->yellow = (color_rgb_t){205, 202, 0};
    palette->red = (color_rgb_t){135, 19, 0};
    palette->blue = (color_rgb_t){5, 64, 158};
    palette->green = (color_rgb_t){39, 102, 60};
    palette->gray_black_y = 0.009f;
    palette->gray_white_y = 0.65f;
    palette->gray_gamma = 1.42f;
    return ESP_OK;
}

// JPEG decoding on host: by default both calls fail, so PNG paths stay
// testable; a test that sets test_jpeg_width/height gets a decoder that
// reports that frame size and fills the (scaled) output with test_jpeg_rgb.
int test_jpeg_width = 0;
int test_jpeg_height = 0;
esp_err_t test_jpeg_decode_result = ESP_OK;
uint8_t test_jpeg_rgb[3] = {128, 128, 128};
int test_jpeg_last_scale = -1;

esp_err_t esp_jpeg_get_image_info(esp_jpeg_image_cfg_t *cfg, esp_jpeg_image_output_t *img)
{
    (void) cfg;
    if (test_jpeg_width <= 0 || test_jpeg_height <= 0) {
        img->width = 0;
        img->height = 0;
        img->output_len = 0;
        return ESP_FAIL;
    }
    img->width = test_jpeg_width;
    img->height = test_jpeg_height;
    img->output_len = (size_t) test_jpeg_width * test_jpeg_height * 3;
    return ESP_OK;
}

esp_err_t esp_jpeg_decode(esp_jpeg_image_cfg_t *cfg, esp_jpeg_image_output_t *img)
{
    test_jpeg_last_scale = cfg->out_scale;
    if (test_jpeg_width <= 0 || test_jpeg_height <= 0) {
        return ESP_FAIL;
    }
    if (test_jpeg_decode_result != ESP_OK) {
        return test_jpeg_decode_result;
    }
    int div = 1 << cfg->out_scale;
    int w = test_jpeg_width / div;
    int h = test_jpeg_height / div;
    size_t len = (size_t) w * h * 3;
    if (len > cfg->outbuf_size) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < len; i += 3) {
        cfg->outbuf[i] = test_jpeg_rgb[0];
        cfg->outbuf[i + 1] = test_jpeg_rgb[1];
        cfg->outbuf[i + 2] = test_jpeg_rgb[2];
    }
    img->width = w;
    img->height = h;
    img->output_len = len;
    return ESP_OK;
}
