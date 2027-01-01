#include "image_processor.h"

#include <limits.h>
#include <math.h>
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <unistd.h>

#include "board_hal.h"
#include "color_palette.h"
#include "config_manager.h"
#include "display_manager.h"
#include "display_type.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "jpeg_decoder.h"
#include "jpeg_header.h"
#include "processing_settings.h"

static const char *TAG = "image_processor";

// Reason for the last processing failure, surfaced in HTTP error responses
static char last_error_msg[128];

static void set_last_error(const char *msg)
{
    strncpy(last_error_msg, msg, sizeof(last_error_msg) - 1);
    last_error_msg[sizeof(last_error_msg) - 1] = '\0';
}

const char *image_processor_get_last_error(void)
{
    return last_error_msg;
}

bool image_processor_can_convert(void)
{
#if CONFIG_SPIRAM
    return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
#else
    // Known at build time, so the compiler leaves the converter out
    return false;
#endif
}

static esp_err_t refuse_conversion(void)
{
    ESP_LOGW(TAG, "No PSRAM to convert this picture");
    set_last_error(
        "This frame can only show pictures prepared for its screen. Its web page, the ESP Frame "
        "app "
        "and the server do that.");
    return ESP_ERR_NOT_SUPPORTED;
}

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

typedef struct {
    int dx;
    int dy;
    int numerator;
    int denominator;
} error_diffusion_t;

// Theoretical palette: the colors written to processed output
static const rgb_t palette[7] = {
    {0, 0, 0},        // Black
    {255, 255, 255},  // White
    {255, 255, 0},    // Yellow
    {255, 0, 0},      // Red
    {0, 0, 0},        // Reserved
    {0, 0, 255},      // Blue
    {0, 255, 0}       // Green
};

static rgb_t palette_measured[7];

// Grayscale ramps indexed by framebuffer nibble: theoretical is the output
// (i * 17); measured is the calibrated ramp used for matching and diffusion.
// clang-format off: 18.1.3 and 18.1.8 disagree on how to break this macro
#define GRAY(v) {(v), (v), (v)}
// clang-format on
static const rgb_t gray_theoretical[16] = {
    GRAY(0),   GRAY(17),  GRAY(34),  GRAY(51),  GRAY(68),  GRAY(85),  GRAY(102), GRAY(119),
    GRAY(136), GRAY(153), GRAY(170), GRAY(187), GRAY(204), GRAY(221), GRAY(238), GRAY(255)};
#undef GRAY
static rgb_t gray_measured[16];

static bool board_is_grayscale(void)
{
    return display_type_is_gray(BOARD_HAL_DISPLAY_TYPE);
}

// Spacing between the ramp levels the panel shows: 1 on GC16, 5 on gc4, 15 on bw.
// The ramps stay 16 entries long, so a level is always the framebuffer nibble.
static int gray_step(void)
{
    return display_type_gray_step(BOARD_HAL_DISPLAY_TYPE);
}

// CIE L* (0..100) of a relative luminance Y (0..1)
static float lstar_from_y(float y)
{
    return y > 0.008856f ? 116.0f * cbrtf(y) - 16.0f : 903.3f * y;
}

// 8-bit sRGB neutral gray for a CIE L*
static uint8_t gray_from_lstar(float lstar)
{
    float y = lstar > 8.0f ? powf((lstar + 16.0f) / 116.0f, 3.0f) : lstar / 903.3f;
    float s = y <= 0.0031308f ? 12.92f * y : 1.055f * powf(y, 1.0f / 2.4f) - 0.055f;
    int v = (int) roundf(s * 255.0f);
    return (uint8_t) (v < 0 ? 0 : (v > 255 ? 255 : v));
}

static esp_err_t load_calibrated_palette(void)
{
    color_palette_t palette;
    esp_err_t err = color_palette_load(&palette);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load palette: %s", esp_err_to_name(err));
        return err;
    }

    palette_measured[0] = (rgb_t){palette.black.r, palette.black.g, palette.black.b};
    palette_measured[1] = (rgb_t){palette.white.r, palette.white.g, palette.white.b};
    palette_measured[2] = (rgb_t){palette.yellow.r, palette.yellow.g, palette.yellow.b};
    palette_measured[3] = (rgb_t){palette.red.r, palette.red.g, palette.red.b};
    palette_measured[5] = (rgb_t){palette.blue.r, palette.blue.g, palette.blue.b};
    palette_measured[6] = (rgb_t){palette.green.r, palette.green.g, palette.green.b};

    if (board_is_grayscale()) {
        // Same math as buildCalibratedGrayRamp() in epaper-image-convert
        float black_l = lstar_from_y(palette.gray_black_y);
        float white_l = lstar_from_y(palette.gray_white_y);
        float gamma = palette.gray_gamma > 0.0f ? palette.gray_gamma : 1.0f;
        for (int i = 0; i < 16; i++) {
            float t = (float) i / 15.0f;
            float shaped = powf(t, gamma);
            uint8_t v = gray_from_lstar(black_l + shaped * (white_l - black_l));
            gray_measured[i] = (rgb_t){v, v, v};
        }
    }

    return ESP_OK;
}

// Precomputed LUTs for sRGB <-> linear conversion
#define LINEAR_TO_SRGB_SIZE 4096
static float srgb_to_linear_lut[256];
static uint8_t linear_to_srgb_lut[LINEAR_TO_SRGB_SIZE];
// Cube root of Lab, read between its points
#define LAB_F_SIZE 512
static float lab_f_lut[LAB_F_SIZE + 1];
static bool luts_initialized = false;

static void init_gamma_luts(void)
{
    if (luts_initialized) {
        return;
    }

    for (int i = 0; i < 256; i++) {
        float s = i / 255.0f;
        srgb_to_linear_lut[i] = s > 0.04045f ? powf((s + 0.055f) / 1.055f, 2.4f) : s / 12.92f;
    }

    for (int i = 0; i < LINEAR_TO_SRGB_SIZE; i++) {
        float lin = (float) i / (LINEAR_TO_SRGB_SIZE - 1);
        float s = lin > 0.0031308f ? 1.055f * powf(lin, 1.0f / 2.4f) - 0.055f : 12.92f * lin;
        int v = (int) roundf(s * 255.0f);
        linear_to_srgb_lut[i] = (uint8_t) (v < 0 ? 0 : (v > 255 ? 255 : v));
    }

    for (int i = 0; i <= LAB_F_SIZE; i++) {
        float t = (float) i / LAB_F_SIZE;
        lab_f_lut[i] = t > 0.008856f ? cbrtf(t) : (903.3f * t + 16.0f) / 116.0f;
    }

    luts_initialized = true;
}

static inline float srgb_to_linear(uint8_t v)
{
    return srgb_to_linear_lut[v];
}

static inline uint8_t linear_to_srgb(float lin)
{
    if (lin <= 0.0f)
        return 0;
    if (lin >= 1.0f)
        return 255;
    int idx = (int) (lin * (LINEAR_TO_SRGB_SIZE - 1) + 0.5f);
    return linear_to_srgb_lut[idx];
}

static inline float lab_f(float t)
{
    float at = (t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t)) * LAB_F_SIZE;
    int i = at < LAB_F_SIZE ? (int) at : LAB_F_SIZE - 1;
    return lab_f_lut[i] + (at - i) * (lab_f_lut[i + 1] - lab_f_lut[i]);
}

// Colors with less Lab chroma than this take on some of the panel's own tint,
// as in epaper-image-convert
#define NEUTRAL_CHROMA 20.0f
// Channels further apart than this always have more chroma: no need to work it out
#define NEUTRAL_MAX_SPREAD 87

// 1 for a neutral color, down to 0 at NEUTRAL_CHROMA. Y is its luminance.
static inline float neutrality(float lr, float lg, float lb, float Y)
{
    float fy = lab_f(Y);
    float a = 500.0f * (lab_f(0.4339499f * lr + 0.3762098f * lg + 0.1898403f * lb) - fy);
    float b = 200.0f * (fy - lab_f(0.0177566f * lr + 0.1094680f * lg + 0.8727754f * lb));
    float chroma2 = a * a + b * b;
    return chroma2 < NEUTRAL_CHROMA * NEUTRAL_CHROMA
               ? 1.0f - sqrtf(chroma2) * (1.0f / NEUTRAL_CHROMA)
               : 0.0f;
}

// Compressed Dynamic Range: scale luminance into the panel's measured range.
// Unlike epaper-image-convert (CIELAB), this avoids a per-pixel Lab round-trip;
// proportional scaling keeps chromaticity. A per-channel remap of every color
// was tried and reverted: it compresses chroma too and washes out midtones.
typedef struct {
    float black_Y;
    float range;
    // What the panel's black and white have of each channel beyond a neutral
    // gray, without which white is dithered with dots that make up for it
    bool tinted;
    float black_tint[3];
    float tint_range[3];  // from that of black to that of white
} cdr_state_t;

static void cdr_init(cdr_state_t *cdr)
{
    init_gamma_luts();

    const rgb_t *mb = board_is_grayscale() ? &gray_measured[0] : &palette_measured[0];
    const rgb_t *mw = board_is_grayscale() ? &gray_measured[15] : &palette_measured[1];
    cdr->black_Y = 0.2126729f * srgb_to_linear(mb->r) + 0.7151522f * srgb_to_linear(mb->g) +
                   0.0721750f * srgb_to_linear(mb->b);
    float white_Y = 0.2126729f * srgb_to_linear(mw->r) + 0.7151522f * srgb_to_linear(mw->g) +
                    0.0721750f * srgb_to_linear(mw->b);
    cdr->range = white_Y - cdr->black_Y;

    const uint8_t black[3] = {mb->r, mb->g, mb->b}, white[3] = {mw->r, mw->g, mw->b};
    for (int c = 0; c < 3; c++) {
        cdr->black_tint[c] = srgb_to_linear(black[c]) - cdr->black_Y;
        cdr->tint_range[c] = srgb_to_linear(white[c]) - white_Y - cdr->black_tint[c];
    }
    cdr->tinted = mb->r != mb->g || mb->g != mb->b || mw->r != mw->g || mw->g != mw->b;

    ESP_LOGI(TAG, "Fast CDR: Display black Y=%.4f, white Y=%.4f (range: %.4f)", cdr->black_Y,
             white_Y, cdr->range);
}

static void cdr_apply_row(const cdr_state_t *cdr, uint8_t *row, int width)
{
    for (int x = 0; x < width; x++) {
        int idx = x * 3;

        float lr = srgb_to_linear(row[idx]);
        float lg = srgb_to_linear(row[idx + 1]);
        float lb = srgb_to_linear(row[idx + 2]);

        float Y = 0.2126729f * lr + 0.7151522f * lg + 0.0721750f * lb;
        float compressed_Y = cdr->black_Y + Y * cdr->range;
        float neutral = 0.0f;
        if (cdr->tinted) {
            uint8_t r = row[idx], g = row[idx + 1], b = row[idx + 2];
            int spread = MAX(MAX(r, g), b) - MIN(MIN(r, g), b);
            if (spread == 0) {
                neutral = 1.0f;
            } else if (spread <= NEUTRAL_MAX_SPREAD) {
                neutral = neutrality(lr, lg, lb, Y);
            }
        }

        if (Y > 1e-6f) {
            float scale = compressed_Y / Y;
            lr *= scale;
            lg *= scale;
            lb *= scale;
        } else {
            lr = lg = lb = cdr->black_Y;
        }

        // The tint has no luminance of its own
        if (neutral > 0.0f) {
            lr += neutral * (cdr->black_tint[0] + Y * cdr->tint_range[0]);
            lg += neutral * (cdr->black_tint[1] + Y * cdr->tint_range[1]);
            lb += neutral * (cdr->black_tint[2] + Y * cdr->tint_range[2]);
        }

        row[idx] = linear_to_srgb(lr);
        row[idx + 1] = linear_to_srgb(lg);
        row[idx + 2] = linear_to_srgb(lb);
    }
}

static int find_closest_color(uint8_t r, uint8_t g, uint8_t b, const rgb_t *pal)
{
    int min_dist = INT_MAX;
    int closest = 1;

    for (int i = 0; i < 7; i++) {
        if (i == 4)
            continue;

        int dr = r - pal[i].r;
        int dg = g - pal[i].g;
        int db = b - pal[i].b;
        int dist = dr * dr + dg * dg + db * db;

        if (dist < min_dist) {
            min_dist = dist;
            closest = i;
        }
    }

    return closest;
}

static int find_closest_gray(uint8_t r, uint8_t g, uint8_t b)
{
    int min_dist = INT_MAX;
    int closest = 15;
    int step = gray_step();

    for (int i = 0; i < 16; i += step) {
        int dr = r - gray_measured[i].r;
        int dg = g - gray_measured[i].g;
        int db = b - gray_measured[i].b;
        int dist = dr * dr + dg * dg + db * db;

        if (dist < min_dist) {
            min_dist = dist;
            closest = i;
        }
    }

    return closest;
}

// Error diffusion matrices, {dx, dy, numerator, denominator}
static const error_diffusion_t floyd_steinberg_matrix[] = {
    {1, 0, 7, 16}, {-1, 1, 3, 16}, {0, 1, 5, 16}, {1, 1, 1, 16}};
static const error_diffusion_t stucki_matrix[] = {
    {1, 0, 8, 42}, {2, 0, 4, 42},  {-2, 1, 2, 42}, {-1, 1, 4, 42}, {0, 1, 8, 42}, {1, 1, 4, 42},
    {2, 1, 2, 42}, {-2, 2, 1, 42}, {-1, 2, 2, 42}, {0, 2, 4, 42},  {1, 2, 2, 42}, {2, 2, 1, 42}};
static const error_diffusion_t burkes_matrix[] = {{1, 0, 8, 32},  {2, 0, 4, 32}, {-2, 1, 2, 32},
                                                  {-1, 1, 4, 32}, {0, 1, 8, 32}, {1, 1, 4, 32},
                                                  {2, 1, 2, 32}};
static const error_diffusion_t sierra_matrix[] = {
    {1, 0, 5, 32}, {2, 0, 3, 32}, {-2, 1, 2, 32}, {-1, 1, 4, 32}, {0, 1, 5, 32},
    {1, 1, 4, 32}, {2, 1, 2, 32}, {-1, 2, 2, 32}, {0, 2, 3, 32},  {1, 2, 2, 32}};

// Row-streaming error diffusion; rows must be fed top to bottom. Grayscale
// diffuses in linear light (16 levels look wrong in gamma space), Spectra in sRGB
// (linear RGB mixes six saturated inks poorly). Three error rows allow dy=2.
typedef struct {
    int width;
    bool grayscale;
    float hi;  // clamp ceiling of the working domain: 1.0 linear, 255.0 sRGB
    const error_diffusion_t *matrix;
    int matrix_size;
    float match_work[16][3];  // measured palette in the working domain
    float *curr_errors;
    float *next_errors;
    float *next2_errors;
} dither_state_t;

static esp_err_t dither_init(dither_state_t *st, int width, dither_algorithm_t algorithm)
{
    init_gamma_luts();

    st->width = width;
    st->grayscale = board_is_grayscale();
    st->hi = st->grayscale ? 1.0f : 255.0f;

    if (st->grayscale) {
        for (int i = 0; i < 16; i++) {
            st->match_work[i][0] = srgb_to_linear(gray_measured[i].r);
            st->match_work[i][1] = srgb_to_linear(gray_measured[i].g);
            st->match_work[i][2] = srgb_to_linear(gray_measured[i].b);
        }
    } else {
        for (int i = 0; i < 7; i++) {
            st->match_work[i][0] = (float) palette_measured[i].r;
            st->match_work[i][1] = (float) palette_measured[i].g;
            st->match_work[i][2] = (float) palette_measured[i].b;
        }
    }

    switch (algorithm) {
    case DITHER_STUCKI:
        st->matrix = stucki_matrix;
        st->matrix_size = sizeof(stucki_matrix) / sizeof(error_diffusion_t);
        break;
    case DITHER_BURKES:
        st->matrix = burkes_matrix;
        st->matrix_size = sizeof(burkes_matrix) / sizeof(error_diffusion_t);
        break;
    case DITHER_SIERRA:
        st->matrix = sierra_matrix;
        st->matrix_size = sizeof(sierra_matrix) / sizeof(error_diffusion_t);
        break;
    case DITHER_FLOYD_STEINBERG:
    default:
        st->matrix = floyd_steinberg_matrix;
        st->matrix_size = sizeof(floyd_steinberg_matrix) / sizeof(error_diffusion_t);
        break;
    }

    st->curr_errors = (float *) heap_caps_calloc(width * 3, sizeof(float), MALLOC_CAP_SPIRAM);
    st->next_errors = (float *) heap_caps_calloc(width * 3, sizeof(float), MALLOC_CAP_SPIRAM);
    st->next2_errors = (float *) heap_caps_calloc(width * 3, sizeof(float), MALLOC_CAP_SPIRAM);

    if (!st->curr_errors || !st->next_errors || !st->next2_errors) {
        ESP_LOGE(TAG, "Failed to allocate error buffers");
        if (st->curr_errors)
            free(st->curr_errors);
        if (st->next_errors)
            free(st->next_errors);
        if (st->next2_errors)
            free(st->next2_errors);
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

static void dither_free(dither_state_t *st)
{
    free(st->curr_errors);
    free(st->next_errors);
    free(st->next2_errors);
}

static void dither_row(dither_state_t *st, uint8_t *row)
{
    for (int x = 0; x < st->width; x++) {
        int idx = x * 3;

        float w[3];
        for (int c = 0; c < 3; c++) {
            float v = st->grayscale ? srgb_to_linear(row[idx + c]) : (float) row[idx + c];
            v += st->curr_errors[idx + c];
            w[c] = v < 0.0f ? 0.0f : (v > st->hi ? st->hi : v);
        }

        // Match in sRGB against the measured palette, output the theoretical
        // color (what the decode paths expect), and diffuse the error against
        // the measured one
        int level;
        const rgb_t *out;
        if (st->grayscale) {
            level =
                find_closest_gray(linear_to_srgb(w[0]), linear_to_srgb(w[1]), linear_to_srgb(w[2]));
            out = &gray_theoretical[level];
        } else {
            level = find_closest_color((uint8_t) (w[0] + 0.5f), (uint8_t) (w[1] + 0.5f),
                                       (uint8_t) (w[2] + 0.5f), palette_measured);
            out = &palette[level];
        }

        row[idx] = out->r;
        row[idx + 1] = out->g;
        row[idx + 2] = out->b;

        float err[3];
        for (int c = 0; c < 3; c++) {
            err[c] = w[c] - st->match_work[level][c];
        }

        for (int i = 0; i < st->matrix_size; i++) {
            int nx = x + st->matrix[i].dx;
            if (nx < 0 || nx >= st->width) {
                continue;
            }

            float *target_errors;
            if (st->matrix[i].dy == 0) {
                target_errors = st->curr_errors;
            } else if (st->matrix[i].dy == 1) {
                target_errors = st->next_errors;
            } else {
                target_errors = st->next2_errors;
            }

            float weight = (float) st->matrix[i].numerator / (float) st->matrix[i].denominator;
            int target_idx = nx * 3;
            target_errors[target_idx] += err[0] * weight;
            target_errors[target_idx + 1] += err[1] * weight;
            target_errors[target_idx + 2] += err[2] * weight;
        }
    }

    float *temp = st->curr_errors;
    st->curr_errors = st->next_errors;
    st->next_errors = st->next2_errors;
    st->next2_errors = temp;
    memset(st->next2_errors, 0, st->width * 3 * sizeof(float));
}

esp_err_t image_processor_init(void)
{
    load_calibrated_palette();
    ESP_LOGI(TAG, "Image processor initialized");
    return ESP_OK;
}

esp_err_t image_processor_reload_palette(void)
{
    esp_err_t err = load_calibrated_palette();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to reload calibrated palette");
        return err;
    }
    ESP_LOGI(TAG, "Calibrated palette reloaded");
    return ESP_OK;
}

// Every stage is row-local, so each output row goes straight to a sink and
// the panel-size image is never materialized (it doesn't fit PSRAM on GC16).

typedef esp_err_t (*row_sink_fn)(void *ctx, int y, const uint8_t *row);

// The configured orientation decides rotation, never the image's own aspect
// ratio (as in epaper-image-convert)
static bool orientation_needs_rotation(void)
{
    bool native_is_landscape = BOARD_HAL_DISPLAY_WIDTH > BOARD_HAL_DISPLAY_HEIGHT;
    bool orient_is_landscape =
        config_manager_get_display_orientation() == DISPLAY_ORIENTATION_LANDSCAPE;
    return native_is_landscape != orient_is_landscape;
}

typedef struct {
    const uint8_t *src;
    int src_w;
    int src_h;
    bool rotate;  // configured orientation differs from the native layout
    int proc_w;   // processing-space dimensions (native, swapped when rotated)
    int proc_h;
    float scale;
    int off_x;
    int off_y;
    bool box;  // downscale: box-average the source footprint; upscale: bilinear
    // Fit mode: pixels outside the content rect are background bars
    bool fit;
    int content_x0;
    int content_y0;
    int content_x1;
    int content_y1;
    uint8_t bg[3];      // theoretical background, fed through CDR + dither
    uint8_t bg_out[3];  // exact output-palette background, repainted post-dither
    // Native panel rows, or processing-space rows (geometry_set_processing_order)
    int out_w;
    int out_h;
    bool processing_order;
    // Row provider for streamed sources, replacing src; rows are requested in
    // non-decreasing order
    const uint8_t *(*get_row)(void *ctx, int src_y);
    void *row_ctx;
} geometry_t;

// "black", else white
static void background_theoretical_rgb(const char *name, uint8_t rgb[3])
{
    uint8_t v = strcmp(name, "black") == 0 ? 0 : 255;
    rgb[0] = rgb[1] = rgb[2] = v;
}

// rotate is passed in so geometry, decoder and sink agree even if the setting
// changes mid-stream
static void geometry_init(geometry_t *geo, const uint8_t *src, int src_w, int src_h, bool rotate)
{
    geo->src = src;
    geo->src_w = src_w;
    geo->src_h = src_h;
    geo->get_row = NULL;
    geo->row_ctx = NULL;

    geo->rotate = rotate;
    geo->proc_w = geo->rotate ? BOARD_HAL_DISPLAY_HEIGHT : BOARD_HAL_DISPLAY_WIDTH;
    geo->proc_h = geo->rotate ? BOARD_HAL_DISPLAY_WIDTH : BOARD_HAL_DISPLAY_HEIGHT;
    geo->out_w = BOARD_HAL_DISPLAY_WIDTH;
    geo->out_h = BOARD_HAL_DISPLAY_HEIGHT;
    geo->processing_order = false;

    // Cover: scale to fill, center-crop the excess
    float scale_x = (float) geo->proc_w / src_w;
    float scale_y = (float) geo->proc_h / src_h;
    geo->scale = fmaxf(scale_x, scale_y);
    geo->off_x = ((int) (src_w * geo->scale) - geo->proc_w) / 2;
    geo->off_y = ((int) (src_h * geo->scale) - geo->proc_h) / 2;

    // Fit: scale to fit and letterbox; off_x/off_y become the negative
    // content origin
    char bg_name[12] = "";
    geo->fit = processing_settings_get_scale_mode() == SCALE_MODE_FIT;
    geo->content_x0 = 0;
    geo->content_y0 = 0;
    geo->content_x1 = geo->proc_w;
    geo->content_y1 = geo->proc_h;
    if (geo->fit) {
        geo->scale = fminf(scale_x, scale_y);
        int content_w = (int) (src_w * geo->scale + 0.5f);
        int content_h = (int) (src_h * geo->scale + 0.5f);
        if (content_w > geo->proc_w)
            content_w = geo->proc_w;
        if (content_h > geo->proc_h)
            content_h = geo->proc_h;
        geo->content_x0 = (geo->proc_w - content_w) / 2;
        geo->content_y0 = (geo->proc_h - content_h) / 2;
        geo->content_x1 = geo->content_x0 + content_w;
        geo->content_y1 = geo->content_y0 + content_h;
        geo->off_x = -geo->content_x0;
        geo->off_y = -geo->content_y0;

        processing_settings_get_background_color(bg_name, sizeof(bg_name));
        background_theoretical_rgb(bg_name, geo->bg);
        if (board_is_grayscale()) {
            int level = find_closest_gray(geo->bg[0], geo->bg[1], geo->bg[2]);
            geo->bg_out[0] = gray_theoretical[level].r;
            geo->bg_out[1] = gray_theoretical[level].g;
            geo->bg_out[2] = gray_theoretical[level].b;
        } else {
            memcpy(geo->bg_out, geo->bg, sizeof(geo->bg_out));
        }
    }

    // Box-average downscales (nearest-neighbor drops thin features and aliases),
    // bilinear upscales; both in gamma space, like epaper-image-convert's canvas
    geo->box = geo->scale < 1.0f;

    if (geo->fit) {
        ESP_LOGI(
            TAG, "Geometry: %dx%d -> %dx%d%s, fit: content %dx%d at (%d,%d) on %s, scale %.2f, %s",
            src_w, src_h, geo->proc_w, geo->proc_h, geo->rotate ? " (rotated to native)" : "",
            geo->content_x1 - geo->content_x0, geo->content_y1 - geo->content_y0, geo->content_x0,
            geo->content_y0, bg_name, geo->scale, geo->box ? "box" : "bilinear");
    } else {
        ESP_LOGI(TAG, "Geometry: %dx%d -> %dx%d%s, cover, scale %.2f, offset (%d,%d), %s", src_w,
                 src_h, geo->proc_w, geo->proc_h, geo->rotate ? " (rotated to native)" : "",
                 geo->scale, geo->off_x, geo->off_y, geo->box ? "box" : "bilinear");
    }
}

// The sink gets processing-space rows and places them itself (as native
// columns when rotated), keeping source reads monotonic for streamed decoding
// and dithering in epaper-image-convert's rotated scanline order
static void geometry_set_processing_order(geometry_t *geo)
{
    geo->processing_order = true;
    geo->out_w = geo->proc_w;
    geo->out_h = geo->proc_h;
}

static const uint8_t *geometry_src_pixel(const geometry_t *geo, int sx, int sy)
{
    if (sx < 0)
        sx = 0;
    if (sx >= geo->src_w)
        sx = geo->src_w - 1;
    if (sy < 0)
        sy = 0;
    if (sy >= geo->src_h)
        sy = geo->src_h - 1;

    const uint8_t *row =
        geo->get_row ? geo->get_row(geo->row_ctx, sy) : geo->src + (size_t) sy * geo->src_w * 3;
    return row + sx * 3;
}

static void geometry_fill_row(const geometry_t *geo, int out_y, uint8_t *row)
{
    for (int out_x = 0; out_x < geo->out_w; out_x++) {
        uint8_t *out = &row[out_x * 3];

        // Output pixel to processing space; identity in processing order. The
        // native-order rotation direction keeps mounted frames' orientation.
        int x, y;
        if (geo->rotate && !geo->processing_order) {
            x = out_y;
            y = geo->proc_h - 1 - out_x;
        } else {
            x = out_x;
            y = out_y;
        }

        if (geo->fit && (x < geo->content_x0 || x >= geo->content_x1 || y < geo->content_y0 ||
                         y >= geo->content_y1)) {
            out[0] = geo->bg[0];
            out[1] = geo->bg[1];
            out[2] = geo->bg[2];
            continue;
        }

        if (geo->box) {
            // Boundary pixels weighted by overlap, so non-integer scales
            // don't blur
            float x0f = (x + geo->off_x) / geo->scale;
            float x1f = (x + 1 + geo->off_x) / geo->scale;
            float y0f = (y + geo->off_y) / geo->scale;
            float y1f = (y + 1 + geo->off_y) / geo->scale;
            int vx0 = (int) floorf(x0f);
            int vx1 = (int) ceilf(x1f);
            int vy0 = (int) floorf(y0f);
            int vy1 = (int) ceilf(y1f);

            float acc[3] = {0.0f, 0.0f, 0.0f};
            float wsum = 0.0f;
            for (int vy_i = vy0; vy_i < vy1; vy_i++) {
                float wy = fminf((float) (vy_i + 1), y1f) - fmaxf((float) vy_i, y0f);
                for (int vx_i = vx0; vx_i < vx1; vx_i++) {
                    float wx = fminf((float) (vx_i + 1), x1f) - fmaxf((float) vx_i, x0f);
                    float w = wx * wy;
                    const uint8_t *p = geometry_src_pixel(geo, vx_i, vy_i);
                    acc[0] += p[0] * w;
                    acc[1] += p[1] * w;
                    acc[2] += p[2] * w;
                    wsum += w;
                }
            }
            out[0] = (uint8_t) (acc[0] / wsum + 0.5f);
            out[1] = (uint8_t) (acc[1] / wsum + 0.5f);
            out[2] = (uint8_t) (acc[2] / wsum + 0.5f);
        } else {
            float fx = (x + 0.5f + geo->off_x) / geo->scale - 0.5f;
            float fy = (y + 0.5f + geo->off_y) / geo->scale - 0.5f;
            int vx0 = (int) floorf(fx);
            int vy0 = (int) floorf(fy);
            float tx = fx - vx0;
            float ty = fy - vy0;

            const uint8_t *p00 = geometry_src_pixel(geo, vx0, vy0);
            const uint8_t *p10 = geometry_src_pixel(geo, vx0 + 1, vy0);
            const uint8_t *p01 = geometry_src_pixel(geo, vx0, vy0 + 1);
            const uint8_t *p11 = geometry_src_pixel(geo, vx0 + 1, vy0 + 1);
            for (int c = 0; c < 3; c++) {
                float top = p00[c] * (1.0f - tx) + p10[c] * tx;
                float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
                out[c] = (uint8_t) (top * (1.0f - ty) + bot * ty + 0.5f);
            }
        }
    }
}

// Repaint letterbox bars after dithering so diffused error leaves no stray dots
static void geometry_repaint_background(const geometry_t *geo, int out_y, uint8_t *row)
{
    if (!geo->fit) {
        return;
    }
    for (int out_x = 0; out_x < geo->out_w; out_x++) {
        int x, y;
        if (geo->rotate && !geo->processing_order) {
            x = out_y;
            y = geo->proc_h - 1 - out_x;
        } else {
            x = out_x;
            y = out_y;
        }
        if (x < geo->content_x0 || x >= geo->content_x1 || y < geo->content_y0 ||
            y >= geo->content_y1) {
            row[out_x * 3] = geo->bg_out[0];
            row[out_x * 3 + 1] = geo->bg_out[1];
            row[out_x * 3 + 2] = geo->bg_out[2];
        }
    }
}

static esp_err_t run_stream(geometry_t *geo, dither_algorithm_t dither_algorithm, row_sink_fn sink,
                            void *sink_ctx)
{
    cdr_state_t cdr;
    cdr_init(&cdr);

    dither_state_t dither;
    esp_err_t err = dither_init(&dither, geo->out_w, dither_algorithm);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t *row = (uint8_t *) heap_caps_malloc(geo->out_w * 3, MALLOC_CAP_SPIRAM);
    if (!row) {
        ESP_LOGE(TAG, "Failed to allocate row buffer");
        dither_free(&dither);
        return ESP_ERR_NO_MEM;
    }

    for (int y = 0; y < geo->out_h && err == ESP_OK; y++) {
        geometry_fill_row(geo, y, row);
        cdr_apply_row(&cdr, row, geo->out_w);
        dither_row(&dither, row);
        geometry_repaint_background(geo, y, row);
        err = sink(sink_ctx, y, row);

        // Yield often enough that IDLE can feed the watchdog: it runs only
        // when every higher-priority task sleeps in the same tick
        if ((y & 7) == 0) {
            vTaskDelay(1);
        }
    }

    heap_caps_free(row);
    dither_free(&dither);
    return err;
}

static esp_err_t process_rgb_stream(const uint8_t *rgb_buffer, int width, int height,
                                    dither_algorithm_t dither_algorithm, row_sink_fn sink,
                                    void *sink_ctx, bool processing_order, bool rotated)
{
    ESP_LOGI(TAG, "Processing RGB buffer: %dx%d", width, height);

    geometry_t geo;
    geometry_init(&geo, rgb_buffer, width, height, rotated);
    if (processing_order) {
        geometry_set_processing_order(&geo);
    }
    return run_stream(&geo, dither_algorithm, sink, sink_ctx);
}

typedef struct {
    FILE *fp;
    png_structp png_ptr;
    png_infop info_ptr;
} png_writer_t;

static esp_err_t png_writer_open(png_writer_t *pw, const char *filename, int width, int height)
{
    memset(pw, 0, sizeof(*pw));

    pw->fp = fopen(filename, "wb");
    if (!pw->fp) {
        ESP_LOGE(TAG, "Failed to open file for writing: %s", filename);
        return ESP_FAIL;
    }

    pw->png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!pw->png_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG write struct");
        fclose(pw->fp);
        pw->fp = NULL;
        return ESP_FAIL;
    }

    pw->info_ptr = png_create_info_struct(pw->png_ptr);
    if (!pw->info_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG info struct");
        png_destroy_write_struct(&pw->png_ptr, NULL);
        fclose(pw->fp);
        memset(pw, 0, sizeof(*pw));
        return ESP_FAIL;
    }

    if (setjmp(png_jmpbuf(pw->png_ptr))) {
        ESP_LOGE(TAG, "PNG encoding error");
        png_destroy_write_struct(&pw->png_ptr, &pw->info_ptr);
        fclose(pw->fp);
        memset(pw, 0, sizeof(*pw));
        return ESP_FAIL;
    }

    png_init_io(pw->png_ptr, pw->fp);
    png_set_IHDR(pw->png_ptr, pw->info_ptr, width, height, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(pw->png_ptr, pw->info_ptr);

    return ESP_OK;
}

static esp_err_t png_writer_row_sink(void *ctx, int y, const uint8_t *row)
{
    (void) y;
    png_writer_t *pw = (png_writer_t *) ctx;

    if (setjmp(png_jmpbuf(pw->png_ptr))) {
        ESP_LOGE(TAG, "PNG encoding error");
        return ESP_FAIL;
    }

    png_write_row(pw->png_ptr, (png_bytep) row);
    return ESP_OK;
}

static esp_err_t png_writer_close(png_writer_t *pw, bool success)
{
    // volatile: modified between setjmp and a potential longjmp from libpng
    volatile esp_err_t err = success ? ESP_OK : ESP_FAIL;

    if (pw->png_ptr) {
        if (success) {
            if (setjmp(png_jmpbuf(pw->png_ptr))) {
                ESP_LOGE(TAG, "PNG encoding error");
                err = ESP_FAIL;
            } else {
                png_write_end(pw->png_ptr, NULL);
            }
        }
        png_destroy_write_struct(&pw->png_ptr, &pw->info_ptr);
    }
    if (pw->fp) {
        fclose(pw->fp);
    }
    memset(pw, 0, sizeof(*pw));

    return err;
}

static esp_err_t decode_jpg_buffer(const uint8_t *jpg_data, size_t jpg_size, uint8_t **rgb_buffer,
                                   int *width, int *height)
{
    esp_jpeg_image_cfg_t jpeg_cfg = {.indata = (uint8_t *) jpg_data,
                                     .indata_size = jpg_size,
                                     .out_format = JPEG_IMAGE_FORMAT_RGB888,
                                     .out_scale = JPEG_IMAGE_SCALE_0};
    esp_jpeg_image_output_t outimg = {0};
    int original_width = 0, original_height = 0;
    // get_image_info reports the first SOF0 but the decoder uses the last;
    // refuse a file where they disagree
    if (esp_jpeg_get_image_info(&jpeg_cfg, &outimg) != ESP_OK ||
        !jpeg_header_frame_size(jpg_data, jpg_size, &original_width, &original_height) ||
        original_width != outimg.width || original_height != outimg.height) {
        ESP_LOGE(TAG, "JPG header rejected (info %dx%d, frame %dx%d)", outimg.width, outimg.height,
                 original_width, original_height);
        set_last_error("Invalid JPG header");
        return ESP_FAIL;
    }

    if (original_width > BOARD_HAL_DISPLAY_WIDTH * 4 ||
        original_height > BOARD_HAL_DISPLAY_HEIGHT * 4)
        jpeg_cfg.out_scale = JPEG_IMAGE_SCALE_1_4;
    else if (original_width > BOARD_HAL_DISPLAY_WIDTH * 2 ||
             original_height > BOARD_HAL_DISPLAY_HEIGHT * 2)
        jpeg_cfg.out_scale = JPEG_IMAGE_SCALE_1_2;

    int div = 1 << jpeg_cfg.out_scale;
    int out_w = original_width / div;
    int out_h = original_height / div;
    // esp_jpeg 1.3.1 computes the size in 32 bits, which a forged frame wraps;
    // 4x the panel each way already exceeds any board's PSRAM
    uint64_t rgb_size = (uint64_t) out_w * out_h * 3;
    uint64_t max_size = (uint64_t) BOARD_HAL_DISPLAY_WIDTH * 4 * BOARD_HAL_DISPLAY_HEIGHT * 4 * 3;
    if (rgb_size == 0 || rgb_size > max_size) {
        ESP_LOGE(TAG, "JPG too large: %dx%d", original_width, original_height);
        set_last_error("Image dimensions too large");
        return ESP_ERR_NO_MEM;
    }

    if (jpeg_cfg.out_scale != JPEG_IMAGE_SCALE_0) {
        ESP_LOGI(TAG, "JPG scaled from %dx%d to %dx%d (scale: 1/%d)", original_width,
                 original_height, out_w, out_h, div);
    } else {
        ESP_LOGI(TAG, "JPG size: %dx%d (no scaling needed)", out_w, out_h);
    }

    *rgb_buffer = (uint8_t *) heap_caps_malloc((size_t) rgb_size, MALLOC_CAP_SPIRAM);
    if (!*rgb_buffer) {
        ESP_LOGE(TAG, "Failed to allocate JPG RGB buffer of %u bytes", (unsigned) rgb_size);
        return ESP_ERR_NO_MEM;
    }

    jpeg_cfg.outbuf = *rgb_buffer;
    jpeg_cfg.outbuf_size = (size_t) rgb_size;
    esp_err_t decode_err = esp_jpeg_decode(&jpeg_cfg, &outimg);
    if (decode_err != ESP_OK) {
        ESP_LOGE(TAG, "JPG decoding failed: %s", esp_err_to_name(decode_err));
        set_last_error("JPG decoding failed");
        heap_caps_free(*rgb_buffer);
        *rgb_buffer = NULL;
        return ESP_FAIL;
    }

    *width = outimg.width;
    *height = outimg.height;
    return ESP_OK;
}

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t offset;
} png_mem_read_t;

static void png_mem_read_callback(png_structp png_ptr, png_bytep data, png_size_t length)
{
    png_mem_read_t *mem = (png_mem_read_t *) png_get_io_ptr(png_ptr);
    if (mem->offset + length > mem->size) {
        png_error(png_ptr, "Read past end of buffer");
        return;
    }
    memcpy(data, mem->data + mem->offset, length);
    mem->offset += length;
}

static bool png_peek_dims(const uint8_t *png_data, size_t png_size, int *width, int *height)
{
    png_mem_read_t mem = {.data = png_data, .size = png_size, .offset = 0};

    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) {
        return false;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return false;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    png_set_read_fn(png_ptr, &mem, png_mem_read_callback);
    png_read_info(png_ptr, info_ptr);
    *width = png_get_image_width(png_ptr, info_ptr);
    *height = png_get_image_height(png_ptr, info_ptr);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    return true;
}

static esp_err_t decode_png_buffer(const uint8_t *png_data, size_t png_size, uint8_t **rgb_buffer,
                                   int *width, int *height)
{
    // Check before png_read_png allocates the whole image and OOMs generically
    int peek_w = 0, peek_h = 0;
    if (png_peek_dims(png_data, png_size, &peek_w, &peek_h) &&
        (size_t) peek_w * peek_h * 3 > 6 * 1024 * 1024) {
        ESP_LOGE(TAG, "PNG image too large for memory: %dx%d (limit 6MB decoded)", peek_w, peek_h);
        return ESP_ERR_NO_MEM;
    }

    png_mem_read_t mem = {.data = png_data, .size = png_size, .offset = 0};

    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG read struct");
        return ESP_FAIL;
    }

    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG info struct");
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return ESP_FAIL;
    }

    if (setjmp(png_jmpbuf(png_ptr))) {
        ESP_LOGE(TAG, "PNG decoding error");
        set_last_error("PNG decoding error");
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_FAIL;
    }

    png_set_read_fn(png_ptr, &mem, png_mem_read_callback);
    png_read_png(png_ptr, info_ptr,
                 PNG_TRANSFORM_STRIP_16 | PNG_TRANSFORM_PACKING | PNG_TRANSFORM_EXPAND |
                     PNG_TRANSFORM_STRIP_ALPHA | PNG_TRANSFORM_GRAY_TO_RGB,
                 NULL);

    *width = png_get_image_width(png_ptr, info_ptr);
    *height = png_get_image_height(png_ptr, info_ptr);
    ESP_LOGI(TAG, "PNG Image info: %dx%d", *width, *height);

    size_t rgb_size = (size_t) *width * *height * 3;
    if (rgb_size > 6 * 1024 * 1024) {
        ESP_LOGE(TAG, "PNG image too large for memory: %zu bytes (limit 6MB)", rgb_size);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_NO_MEM;
    }

    *rgb_buffer = (uint8_t *) heap_caps_malloc(rgb_size, MALLOC_CAP_SPIRAM);
    if (!*rgb_buffer) {
        ESP_LOGE(TAG, "Failed to allocate PNG RGB buffer of %zu bytes", rgb_size);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_ERR_NO_MEM;
    }

    png_bytep *row_pointers = png_get_rows(png_ptr, info_ptr);
    int channels = png_get_channels(png_ptr, info_ptr);
    if (channels != 3) {
        ESP_LOGE(TAG, "Unsupported channel count: %d", channels);
        set_last_error("Unsupported PNG pixel format");
        heap_caps_free(*rgb_buffer);
        *rgb_buffer = NULL;
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return ESP_FAIL;
    }

    for (int y = 0; y < *height; y++) {
        memcpy(*rgb_buffer + y * (*width) * 3, row_pointers[y], (*width) * 3);
    }

    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    return ESP_OK;
}

// Streamed PNG source: rows are decoded on demand into a small ring buffer
// instead of decoding the whole image (7.9 MB on GC16, more than free PSRAM).
// Interlaced PNGs can't stream.

typedef struct {
    png_structp png_ptr;
    png_infop info_ptr;
    png_mem_read_t mem;
    uint8_t *ring;  // ring_rows decoded source rows
    int ring_rows;
    int width;
    int height;
    int rows_decoded;
    bool error;  // a row failed to decode; the pass must be failed
} png_stream_src_t;

static void png_stream_close(png_stream_src_t *src)
{
    if (src->png_ptr) {
        png_destroy_read_struct(&src->png_ptr, src->info_ptr ? &src->info_ptr : NULL, NULL);
    }
    if (src->ring) {
        heap_caps_free(src->ring);
    }
    memset(src, 0, sizeof(*src));
}

// With *supported true, run png_stream_run() then png_stream_close(); false
// means use the buffered path (src already closed). png_data must outlive
// png_stream_close(). Native-row sinks can't stream rotated output: the first
// output row would read the last source column.
static esp_err_t png_stream_open(png_stream_src_t *src, const uint8_t *png_data, size_t png_size,
                                 bool native_row_order, bool rotated, bool *supported)
{
    memset(src, 0, sizeof(*src));
    *supported = false;

    src->mem = (png_mem_read_t){.data = png_data, .size = png_size, .offset = 0};

    src->png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!src->png_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG read struct");
        return ESP_FAIL;
    }
    src->info_ptr = png_create_info_struct(src->png_ptr);
    if (!src->info_ptr) {
        ESP_LOGE(TAG, "Failed to create PNG info struct");
        png_stream_close(src);
        return ESP_FAIL;
    }

    if (setjmp(png_jmpbuf(src->png_ptr))) {
        ESP_LOGE(TAG, "PNG decoding error");
        set_last_error("PNG decoding error");
        png_stream_close(src);
        return ESP_FAIL;
    }

    png_set_read_fn(src->png_ptr, &src->mem, png_mem_read_callback);
    png_read_info(src->png_ptr, src->info_ptr);

    src->width = png_get_image_width(src->png_ptr, src->info_ptr);
    src->height = png_get_image_height(src->png_ptr, src->info_ptr);

    // Cap dimensions so a small, highly compressible upload can't demand
    // minutes of resampling
    if (src->width <= 0 || src->height <= 0 || src->width > 16384 || src->height > 16384 ||
        (int64_t) src->width * src->height > 24 * 1024 * 1024) {
        ESP_LOGE(TAG, "PNG too large to process: %dx%d", src->width, src->height);
        set_last_error("Image dimensions too large");
        png_stream_close(src);
        return ESP_ERR_INVALID_SIZE;
    }

    if ((native_row_order && rotated) ||
        png_get_interlace_type(src->png_ptr, src->info_ptr) != PNG_INTERLACE_NONE) {
        png_stream_close(src);
        return ESP_OK;
    }

    // Normalize to RGB888, like decode_png_buffer
    png_byte color_type = png_get_color_type(src->png_ptr, src->info_ptr);
    png_byte bit_depth = png_get_bit_depth(src->png_ptr, src->info_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(src->png_ptr);
    if (bit_depth < 8)
        png_set_packing(src->png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(src->png_ptr);
    bool has_trns = png_get_valid(src->png_ptr, src->info_ptr, PNG_INFO_tRNS) != 0;
    if (has_trns)
        png_set_tRNS_to_alpha(src->png_ptr);
    if (bit_depth == 16)
        png_set_strip_16(src->png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(src->png_ptr);
    if (color_type == PNG_COLOR_TYPE_RGB_ALPHA || color_type == PNG_COLOR_TYPE_GRAY_ALPHA ||
        has_trns)
        // tRNS expansion above adds alpha too
        png_set_strip_alpha(src->png_ptr);
    png_read_update_info(src->png_ptr, src->info_ptr);

    if (png_get_channels(src->png_ptr, src->info_ptr) != 3) {
        // Let the buffered path report the unsupported layout
        png_stream_close(src);
        return ESP_OK;
    }

    // Size the ring for fit mode's larger footprint regardless of the setting,
    // so a mid-stream change can't shrink it under the geometry
    int proc_w = rotated ? BOARD_HAL_DISPLAY_HEIGHT : BOARD_HAL_DISPLAY_WIDTH;
    int proc_h = rotated ? BOARD_HAL_DISPLAY_WIDTH : BOARD_HAL_DISPLAY_HEIGHT;
    float scale_x = (float) proc_w / src->width;
    float scale_y = (float) proc_h / src->height;
    float scale = fminf(scale_x, scale_y);
    int window = scale < 1.0f ? (int) ceilf(1.0f / scale) + 2 : 3;
    if (window > src->height) {
        window = src->height;
    }
    src->ring = (uint8_t *) heap_caps_malloc((size_t) window * src->width * 3,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!src->ring) {
        ESP_LOGE(TAG, "Failed to allocate PNG stream ring buffer");
        png_stream_close(src);
        return ESP_ERR_NO_MEM;
    }
    src->ring_rows = window;

    *supported = true;
    return ESP_OK;
}

static const uint8_t *png_stream_get_row(void *ctx, int src_y)
{
    png_stream_src_t *src = (png_stream_src_t *) ctx;

    if (!src->error && src->rows_decoded <= src_y) {
        // Arm the longjmp around the decode only, so a corrupt row can't skip
        // run_stream's cleanup; stale ring rows are served and the pass is
        // failed afterwards
        if (setjmp(png_jmpbuf(src->png_ptr))) {
            ESP_LOGE(TAG, "PNG decoding error");
            set_last_error("PNG decoding error");
            src->error = true;
        } else {
            while (src->rows_decoded <= src_y) {
                uint8_t *slot =
                    src->ring + (size_t) (src->rows_decoded % src->ring_rows) * src->width * 3;
                png_read_row(src->png_ptr, (png_bytep) slot, NULL);
                src->rows_decoded++;
                // A cover crop can skip far ahead; let IDLE feed the watchdog
                if ((src->rows_decoded & 63) == 0) {
                    vTaskDelay(1);
                }
            }
        }
    }

    return src->ring + (size_t) (src_y % src->ring_rows) * src->width * 3;
}

static esp_err_t png_stream_run(png_stream_src_t *src, dither_algorithm_t dither_algorithm,
                                row_sink_fn sink, void *sink_ctx, bool processing_order,
                                bool rotated)
{
    ESP_LOGI(TAG, "Streaming PNG: %dx%d (%d-row window)", src->width, src->height, src->ring_rows);

    geometry_t geo;
    geometry_init(&geo, NULL, src->width, src->height, rotated);
    if (processing_order) {
        geometry_set_processing_order(&geo);
    }
    geo.get_row = png_stream_get_row;
    geo.row_ctx = src;

    esp_err_t err = run_stream(&geo, dither_algorithm, sink, sink_ctx);
    if (err == ESP_OK && src->error) {
        err = ESP_FAIL;
    }
    return err;
}

image_format_t image_processor_detect_format_buffer(const uint8_t *data, size_t size)
{
    if (size < 8) {
        return IMAGE_FORMAT_UNKNOWN;
    }

    if (data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47 &&
        data[4] == 0x0D && data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A) {
        return IMAGE_FORMAT_PNG;
    } else if (data[0] == 0x42 && data[1] == 0x4D) {
        return IMAGE_FORMAT_BMP;
    } else if (data[0] == 0xFF && data[1] == 0xD8) {
        return IMAGE_FORMAT_JPG;
    } else if (data[0] == 0x1F && data[1] == 0x8B) {
        return IMAGE_FORMAT_EPD_GZ;
    }

    return IMAGE_FORMAT_UNKNOWN;
}

// Display sinks take processing-order rows; rotated, each is a native column
typedef struct {
    bool rotated;
    int proc_w;
    int proc_h;
} display_sink_ctx_t;

static esp_err_t display_row_sink(void *ctx, int y, const uint8_t *row)
{
    display_sink_ctx_t *d = (display_sink_ctx_t *) ctx;
    if (d->rotated) {
        return display_manager_push_rgb_column(d->proc_h - 1 - y, row, d->proc_w);
    }
    return display_manager_push_rgb_row(y, row, BOARD_HAL_DISPLAY_WIDTH);
}

esp_err_t image_processor_process_to_display(const uint8_t *input_data, size_t input_size,
                                             image_format_t format,
                                             dither_algorithm_t dither_algorithm,
                                             const display_publish_t *pub)
{
    if (!input_data || input_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *algo_names[] = {"floyd-steinberg", "stucki", "burkes", "sierra"};
    ESP_LOGI(TAG, "Processing buffer to display (%zu bytes, format: %d, dither: %s)", input_size,
             format, algo_names[dither_algorithm]);

    last_error_msg[0] = '\0';
    if (!image_processor_can_convert()) {
        return refuse_conversion();
    }

    esp_err_t err;

    // Display sinks accept processing order, so PNGs stream regardless of
    // rotation
    display_sink_ctx_t sink_ctx = {
        .rotated = orientation_needs_rotation(),
        .proc_w = 0,
        .proc_h = 0,
    };
    sink_ctx.proc_w = sink_ctx.rotated ? BOARD_HAL_DISPLAY_HEIGHT : BOARD_HAL_DISPLAY_WIDTH;
    sink_ctx.proc_h = sink_ctx.rotated ? BOARD_HAL_DISPLAY_WIDTH : BOARD_HAL_DISPLAY_HEIGHT;

    if (format == IMAGE_FORMAT_PNG) {
        png_stream_src_t stream;
        bool streamable = false;
        err =
            png_stream_open(&stream, input_data, input_size, false, sink_ctx.rotated, &streamable);
        if (err != ESP_OK) {
            return err;
        }
        if (streamable) {
            err = display_manager_begin_rgb_stream(pub);
            if (err == ESP_OK) {
                err = png_stream_run(&stream, dither_algorithm, display_row_sink, &sink_ctx, true,
                                     sink_ctx.rotated);
                {
                    esp_err_t end_err = display_manager_end_rgb_stream(err == ESP_OK, pub);
                    if (err == ESP_OK) {
                        err = end_err;
                    }
                }
            }
            png_stream_close(&stream);
            return err;
        }
        // Interlaced: fall through to the buffered decode
    }

    uint8_t *rgb_buffer = NULL;
    int width = 0, height = 0;

    if (format == IMAGE_FORMAT_JPG) {
        err = decode_jpg_buffer(input_data, input_size, &rgb_buffer, &width, &height);
    } else if (format == IMAGE_FORMAT_PNG) {
        err = decode_png_buffer(input_data, input_size, &rgb_buffer, &width, &height);
    } else {
        ESP_LOGE(TAG, "Unsupported image format for buffer processing: %d", format);
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Decoded image: %dx%d", width, height);

    err = display_manager_begin_rgb_stream(pub);
    if (err == ESP_OK) {
        err = process_rgb_stream(rgb_buffer, width, height, dither_algorithm, display_row_sink,
                                 &sink_ctx, true, sink_ctx.rotated);

        // Free the source before the snapshot, whose zlib state needs PSRAM
        heap_caps_free(rgb_buffer);
        rgb_buffer = NULL;

        esp_err_t end_err = display_manager_end_rgb_stream(err == ESP_OK, pub);
        if (err == ESP_OK) {
            err = end_err;
        }
    }

    heap_caps_free(rgb_buffer);
    return err;
}

esp_err_t image_processor_process(const char *input_path, const char *output_path,
                                  dither_algorithm_t dither_algorithm)
{
    const char *algo_names[] = {"floyd-steinberg", "stucki", "burkes", "sierra"};
    ESP_LOGI(TAG, "Processing %s -> %s (dither: %s)", input_path, output_path,
             algo_names[dither_algorithm]);

    last_error_msg[0] = '\0';
    if (!image_processor_can_convert()) {
        return refuse_conversion();
    }

    image_format_t format = image_processor_detect_format(input_path);
    if (format == IMAGE_FORMAT_UNKNOWN || format == IMAGE_FORMAT_BMP) {
        ESP_LOGE(TAG, "Unsupported image format for processing");
        return ESP_FAIL;
    }

    FILE *fp = fopen(input_path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open input file: %s", input_path);
        return ESP_FAIL;
    }

    fseek(fp, 0, SEEK_END);
    long file_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    uint8_t *file_buffer = heap_caps_malloc(file_size, MALLOC_CAP_SPIRAM);
    if (!file_buffer) {
        ESP_LOGE(TAG, "Failed to allocate file buffer of %ld bytes", file_size);
        fclose(fp);
        return ESP_ERR_NO_MEM;
    }

    size_t read_bytes = fread(file_buffer, 1, file_size, fp);
    fclose(fp);

    if (read_bytes != file_size) {
        ESP_LOGE(TAG, "Failed to read entire file");
        heap_caps_free(file_buffer);
        return ESP_FAIL;
    }

    esp_err_t err;
    bool rotated = orientation_needs_rotation();

    if (format == IMAGE_FORMAT_PNG) {
        png_stream_src_t stream;
        bool streamable = false;
        err = png_stream_open(&stream, file_buffer, file_size, true, rotated, &streamable);
        if (err != ESP_OK) {
            heap_caps_free(file_buffer);
            return err;
        }
        if (streamable) {
            ESP_LOGI(TAG, "Writing PNG output to %s", output_path);
            png_writer_t writer;
            err = png_writer_open(&writer, output_path, BOARD_HAL_DISPLAY_WIDTH,
                                  BOARD_HAL_DISPLAY_HEIGHT);
            if (err == ESP_OK) {
                err = png_stream_run(&stream, dither_algorithm, png_writer_row_sink, &writer, false,
                                     rotated);
                esp_err_t close_err = png_writer_close(&writer, err == ESP_OK);
                if (err == ESP_OK) {
                    err = close_err;
                }
            }
            png_stream_close(&stream);
            heap_caps_free(file_buffer);

            if (err == ESP_OK) {
                ESP_LOGI(TAG, "Successfully wrote PNG to %s", output_path);
            } else {
                unlink(output_path);
            }
            return err;
        }
        // Rotated or interlaced: fall through to the buffered decode
    }

    uint8_t *rgb_buffer = NULL;
    int width = 0, height = 0;

    if (format == IMAGE_FORMAT_JPG) {
        err = decode_jpg_buffer(file_buffer, file_size, &rgb_buffer, &width, &height);
    } else if (format == IMAGE_FORMAT_PNG) {
        err = decode_png_buffer(file_buffer, file_size, &rgb_buffer, &width, &height);
    } else {
        heap_caps_free(file_buffer);
        return ESP_ERR_NOT_SUPPORTED;
    }

    heap_caps_free(file_buffer);

    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Decoded image: %dx%d", width, height);

    ESP_LOGI(TAG, "Writing PNG output to %s", output_path);
    png_writer_t writer;
    err = png_writer_open(&writer, output_path, BOARD_HAL_DISPLAY_WIDTH, BOARD_HAL_DISPLAY_HEIGHT);
    if (err == ESP_OK) {
        err = process_rgb_stream(rgb_buffer, width, height, dither_algorithm, png_writer_row_sink,
                                 &writer, false, rotated);
        // Keep the processing error (callers map ESP_ERR_NO_MEM specially)
        esp_err_t close_err = png_writer_close(&writer, err == ESP_OK);
        if (err == ESP_OK) {
            err = close_err;
        }
    }

    heap_caps_free(rgb_buffer);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Successfully wrote PNG to %s", output_path);
    } else {
        unlink(output_path);
    }

    return err;
}

// True when (r,g,b) is a theoretical output color for this board
static bool pixel_in_output_palette(uint8_t r, uint8_t g, uint8_t b)
{
    if (board_is_grayscale()) {
        // Ramp levels are neutral multiples of 17, spaced by gray_step()
        return r == g && g == b && r % (17 * gray_step()) == 0;
    }
    for (int i = 0; i < 7; i++) {
        if (i == 4)
            continue;  // reserved
        if (r == palette[i].r && g == palette[i].g && b == palette[i].b) {
            return true;
        }
    }
    return false;
}

// Row by row, checks panel dimensions and that every pixel is an output color.
// With paint_rows, valid rows are also pushed to the display stream; a failed
// check just leaves it unrefreshed. Expects a fresh read struct with its IO set;
// arms its own longjmp, so callers only destroy the structs.
static bool check_processed_png(png_structp png_ptr, png_infop info_ptr, bool paint_rows)
{
    png_bytep volatile row = NULL;

    if (setjmp(png_jmpbuf(png_ptr))) {
        ESP_LOGE(TAG, "PNG error during check");
        free((void *) row);
        return false;
    }

    png_read_info(png_ptr, info_ptr);

    int width = png_get_image_width(png_ptr, info_ptr);
    int height = png_get_image_height(png_ptr, info_ptr);

    if (width != BOARD_HAL_DISPLAY_WIDTH || height != BOARD_HAL_DISPLAY_HEIGHT) {
        ESP_LOGI(TAG, "Dimensions mismatch: %dx%d (expected %dx%d)", width, height,
                 BOARD_HAL_DISPLAY_WIDTH, BOARD_HAL_DISPLAY_HEIGHT);
        return false;
    }

    // Our output is never interlaced
    if (png_get_interlace_type(png_ptr, info_ptr) != PNG_INTERLACE_NONE) {
        ESP_LOGI(TAG, "Interlaced PNG, treating as unprocessed");
        return false;
    }

    // Force 8-bit RGB for the 3-bytes-per-pixel walk below
    png_set_expand(png_ptr);
    png_set_strip_16(png_ptr);
    png_set_strip_alpha(png_ptr);
    png_set_packing(png_ptr);
    png_set_palette_to_rgb(png_ptr);
    png_read_update_info(png_ptr, info_ptr);

    if (png_get_channels(png_ptr, info_ptr) != 3) {
        ESP_LOGI(TAG, "Not RGB format");
        return false;
    }

    row = (png_bytep) malloc(png_get_rowbytes(png_ptr, info_ptr));
    if (!row) {
        ESP_LOGE(TAG, "Failed to allocate row buffer");
        return false;
    }

    bool valid = true;
    for (int y = 0; y < height && valid; y++) {
        png_read_row(png_ptr, row, NULL);

        for (int x = 0; x < width; x++) {
            if (!pixel_in_output_palette(row[x * 3], row[x * 3 + 1], row[x * 3 + 2])) {
                ESP_LOGI(TAG, "Pixel (%d,%d) color (%d,%d,%d) not in palette", x, y, row[x * 3],
                         row[x * 3 + 1], row[x * 3 + 2]);
                valid = false;
                break;
            }
        }

        if (valid && paint_rows) {
            display_manager_push_rgb_row(y, (const uint8_t *) row, width);
        }

        // Let IDLE feed the watchdog
        if ((y & 15) == 0) {
            vTaskDelay(1);
        }
    }

    free((void *) row);
    return valid;
}

esp_err_t image_processor_process_or_display_png(const char *path,
                                                 dither_algorithm_t dither_algorithm,
                                                 const display_publish_t *pub, bool release_source)
{
    if (!path) {
        return ESP_ERR_INVALID_ARG;
    }

    // Fast path: validate and paint a pre-processed PNG straight from the file,
    // with no RAM copy; a failed validation leaves the panel untouched and
    // falls back to full processing
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open %s", path);
        return ESP_FAIL;
    }

    uint8_t sig[8];
    if (fread(sig, 1, 8, fp) == 8 && png_sig_cmp(sig, 0, 8) == 0) {
        png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
        png_infop info_ptr = png_ptr ? png_create_info_struct(png_ptr) : NULL;
        if (png_ptr && info_ptr) {
            png_init_io(png_ptr, fp);
            png_set_sig_bytes(png_ptr, 8);

            esp_err_t err = display_manager_begin_rgb_stream(pub);
            if (err != ESP_OK) {
                png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
                fclose(fp);
                return err;
            }

            bool displayed = check_processed_png(png_ptr, info_ptr, true);
            esp_err_t end_err = display_manager_end_rgb_stream(displayed, pub);
            png_destroy_read_struct(&png_ptr, &info_ptr, NULL);

            if (displayed) {
                fclose(fp);
                ESP_LOGI(TAG, "Displayed pre-processed PNG in a single decode");
                return end_err;
            }
            ESP_LOGI(TAG, "PNG needs processing");
        } else if (png_ptr) {
            png_destroy_read_struct(&png_ptr, NULL, NULL);
        }
    }
    fclose(fp);

    if (!image_processor_can_convert()) {
        return refuse_conversion();
    }

    // Full processing needs the compressed source in RAM
    fp = fopen(path, "rb");
    if (!fp) {
        return ESP_FAIL;
    }
    fseek(fp, 0, SEEK_END);
    long file_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (file_size <= 0) {
        fclose(fp);
        return ESP_FAIL;
    }
    uint8_t *file_buffer = (uint8_t *) heap_caps_malloc(file_size, MALLOC_CAP_SPIRAM);
    if (!file_buffer) {
        fclose(fp);
        return ESP_ERR_NO_MEM;
    }
    size_t read_bytes = fread(file_buffer, 1, file_size, fp);
    fclose(fp);
    if (read_bytes != (size_t) file_size) {
        heap_caps_free(file_buffer);
        return ESP_FAIL;
    }

    if (release_source) {
        // MemFS files live in PSRAM; don't keep two copies alongside the decoder
        unlink(path);
    }

    esp_err_t err = image_processor_process_to_display(file_buffer, (size_t) file_size,
                                                       IMAGE_FORMAT_PNG, dither_algorithm, pub);
    heap_caps_free(file_buffer);
    return err;
}

image_format_t image_processor_detect_format(const char *input_path)
{
    FILE *fp = fopen(input_path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open file for format detection: %s", input_path);
        return IMAGE_FORMAT_UNKNOWN;
    }

    uint8_t magic[8];
    size_t read = fread(magic, 1, 8, fp);
    fclose(fp);

    if (read < 2) {
        return IMAGE_FORMAT_UNKNOWN;
    }

    if (read >= 8 && magic[0] == 0x89 && magic[1] == 0x50 && magic[2] == 0x4E && magic[3] == 0x47 &&
        magic[4] == 0x0D && magic[5] == 0x0A && magic[6] == 0x1A && magic[7] == 0x0A) {
        return IMAGE_FORMAT_PNG;
    } else if (magic[0] == 0x42 && magic[1] == 0x4D) {
        return IMAGE_FORMAT_BMP;
    } else if (magic[0] == 0xFF && magic[1] == 0xD8) {
        return IMAGE_FORMAT_JPG;
    } else if (magic[0] == 0x1F && magic[1] == 0x8B) {
        return IMAGE_FORMAT_EPD_GZ;
    }

    return IMAGE_FORMAT_UNKNOWN;
}
