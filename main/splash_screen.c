#include "splash_screen.h"

#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "board_hal.h"
#include "config_manager.h"
#include "display_manager.h"
#include "display_type.h"
#include "esp_log.h"
#include "frame_stream.h"
#include "qrcode.h"
#include "splash_data/splash_meta.h"
#include "utils.h"
#include "wifi_qr.h"

static const char *TAG = "splash_screen";

// The generated screens name the board's keys. A bare idf.py or ninja build
// keeps the last board's.
_Static_assert(__builtin_strcmp(SPLASH_BOARD, BOARD_HAL_NAME) == 0,
               "splash screens are for another board: build with ./build.py --board");

// Embedded EPDGZ screens (generated at build time for the target board)
extern const uint8_t splash_epdgz_start[] asm("_binary_splash_epdgz_start");
extern const uint8_t splash_epdgz_end[] asm("_binary_splash_epdgz_end");
extern const uint8_t setup_complete_epdgz_start[] asm("_binary_setup_complete_epdgz_start");
extern const uint8_t setup_complete_epdgz_end[] asm("_binary_setup_complete_epdgz_end");
extern const uint8_t wifi_rejected_epdgz_start[] asm("_binary_wifi_rejected_epdgz_start");
extern const uint8_t wifi_rejected_epdgz_end[] asm("_binary_wifi_rejected_epdgz_end");
extern const uint8_t hotspot_complete_epdgz_start[] asm("_binary_hotspot_complete_epdgz_start");
extern const uint8_t hotspot_complete_epdgz_end[] asm("_binary_hotspot_complete_epdgz_end");

// E-paper palette indices
#define EPD_BLACK 0
#define EPD_WHITE 1

// On grayscale (gc*) panels "white" is gray level 15, not the Spectra index 1;
// drawing the QR with index 1 puts its quiet zone at near-black.
static inline uint8_t splash_white_nibble(void)
{
    return display_type_is_gray(BOARD_HAL_DISPLAY_TYPE) ? 0x0F : EPD_WHITE;
}

#define QR_MAX_VERSION 10
#define QR_MAX_MODULES (4 * QR_MAX_VERSION + 17)

typedef struct {
    int pos_x;
    int pos_y;
    int target_size;
    int size;  // modules a side; 0 until generated
    uint8_t modules[QR_MAX_MODULES][QR_MAX_MODULES];
} splash_qr_t;

// Too big for the stack, and esp_qrcode_generate's callback takes no context.
// One screen is drawn at a time (display_manager_lock).
static splash_qr_t s_qr;

// (x, y) is relative to the rect origin; r is the corner radius
static bool in_rounded_rect(int x, int y, int w, int h, int r)
{
    if (x < r && y < r) {
        int dx = r - x, dy = r - y;
        return dx * dx + dy * dy <= r * r;
    }
    if (x >= w - r && y < r) {
        int dx = x - (w - r - 1), dy = r - y;
        return dx * dx + dy * dy <= r * r;
    }
    if (x < r && y >= h - r) {
        int dx = r - x, dy = y - (h - r - 1);
        return dx * dx + dy * dy <= r * r;
    }
    if (x >= w - r && y >= h - r) {
        int dx = x - (w - r - 1), dy = y - (h - r - 1);
        return dx * dx + dy * dy <= r * r;
    }
    return true;
}

static void qr_capture_callback(esp_qrcode_handle_t qrcode)
{
    int size = esp_qrcode_get_size(qrcode);
    if (size > QR_MAX_MODULES) {
        return;
    }
    for (int qy = 0; qy < size; qy++) {
        for (int qx = 0; qx < size; qx++) {
            s_qr.modules[qy][qx] = esp_qrcode_get_module(qrcode, qx, qy);
        }
    }
    s_qr.size = size;
}

static esp_err_t qr_generate(const char *text, int ecc_level, int x, int y, int target_size)
{
    s_qr.pos_x = x;
    s_qr.pos_y = y;
    s_qr.target_size = target_size;
    s_qr.size = 0;
    esp_qrcode_config_t qr_cfg = {
        .display_func = qr_capture_callback,
        .max_qrcode_version = QR_MAX_VERSION,
        .qrcode_ecc_level = ecc_level,
    };
    // The QR component logs its text, a hotspot password with it
    esp_log_level_set("QRCODE", ESP_LOG_WARN);
    esp_err_t err = esp_qrcode_generate(&qr_cfg, text);
    if (err == ESP_OK && s_qr.size == 0) {
        err = ESP_FAIL;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to generate the QR code");
    }
    return err;
}

// Draw the QR code's part of row y: a white rounded card, then the modules
static void qr_draw_row(int y, uint8_t *row)
{
    // Matches the SVG placeholder <rect rx="4" width="target_size+8" height="target_size+8"/>
    const int pad = 4;
    const int card = s_qr.target_size + pad * 2;
    const int card_y = y - (s_qr.pos_y - pad);
    if (card_y < 0 || card_y >= card) {
        return;
    }
    for (int x = 0; x < card; x++) {
        if (in_rounded_rect(x, card_y, card, card, pad)) {
            frame_stream_set_pixel(row, s_qr.pos_x - pad + x, splash_white_nibble());
        }
    }

    // Fractional module size fills target_size exactly, like the SVG app QR
    float module_f = (float) s_qr.target_size / s_qr.size;
    for (int qy = 0; qy < s_qr.size; qy++) {
        if (y < s_qr.pos_y + (int) (qy * module_f) ||
            y >= s_qr.pos_y + (int) ((qy + 1) * module_f)) {
            continue;
        }
        for (int qx = 0; qx < s_qr.size; qx++) {
            if (!s_qr.modules[qy][qx]) {
                continue;
            }
            int px1 = s_qr.pos_x + (int) ((qx + 1) * module_f);
            for (int x = s_qr.pos_x + (int) (qx * module_f); x < px1; x++) {
                frame_stream_set_pixel(row, x, EPD_BLACK);
            }
        }
    }
}

typedef struct {
    z_stream strm;
    bool ended;  // no more image data; the remaining rows stay white
    bool with_qr;
} splash_rows_t;

static esp_err_t splash_fill_row(void *ctx, int y, uint8_t *row)
{
    splash_rows_t *sr = ctx;
    const size_t row_bytes = frame_stream_row_bytes();
    memset(row, splash_white_nibble() * 0x11, row_bytes);

    sr->strm.next_out = row;
    sr->strm.avail_out = row_bytes;
    while (!sr->ended && sr->strm.avail_out > 0) {
        int ret = inflate(&sr->strm, Z_NO_FLUSH);
        if (ret == Z_STREAM_END) {
            sr->ended = true;
        } else if (ret != Z_OK) {
            ESP_LOGE(TAG, "Decompression failed: %d", ret);
            return ESP_FAIL;
        }
    }

    // Screens are built for the board's default panel; inks shown on a grayscale
    // panel picked at runtime (e.g. a 7.5" on the XIAO EE04) would turn white black.
    if (!display_type_is_gray(SPLASH_DISPLAY_TYPE) &&
        display_type_is_gray(BOARD_HAL_DISPLAY_TYPE)) {
        display_type_inks_to_grays(row, row_bytes - sr->strm.avail_out);
    }
    if (sr->with_qr) {
        qr_draw_row(y, row);
    }
    return ESP_OK;
}

// Show an embedded screen, with s_qr drawn over it if asked
static esp_err_t show_screen(const uint8_t *start, const uint8_t *end, bool with_qr,
                             const char *name)
{
    ESP_LOGI(TAG, "Showing the %s screen (%dx%d)", name, BOARD_HAL_DISPLAY_WIDTH,
             BOARD_HAL_DISPLAY_HEIGHT);
    splash_rows_t sr = {
        .strm = {.next_in = (Bytef *) start, .avail_in = (uInt) (end - start)},
        .with_qr = with_qr,
    };
    // 16 + MAX_WBITS enables gzip decoding
    if (inflateInit2(&sr.strm, 16 + MAX_WBITS) != Z_OK) {
        ESP_LOGE(TAG, "inflateInit2 failed");
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = display_manager_show_rows(splash_fill_row, &sr);
    inflateEnd(&sr.strm);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to show the %s screen: %s", name, esp_err_to_name(err));
    }
    return err;
}

// The splash art with a WiFi QR that joins the frame's hotspot with password
static esp_err_t display_join_screen(const char *ap_password)
{
    const char *ap_ssid = get_setup_ap_ssid();
    char wifi_qr_data[128];
    wifi_qr_payload(wifi_qr_data, sizeof(wifi_qr_data), ap_ssid, ap_password);

    // Low ECC keeps the payload, password included, at version 3: the module
    // size the open-network QR had at medium
    ESP_LOGI(TAG, "Generating WiFi QR code for: %s", ap_ssid);
    esp_err_t err = qr_generate(wifi_qr_data, ESP_QRCODE_ECC_LOW, SPLASH_WIFI_QR_X,
                                SPLASH_WIFI_QR_Y, SPLASH_WIFI_QR_SIZE);
    return err == ESP_OK ? show_screen(splash_epdgz_start, splash_epdgz_end, true, "splash") : err;
}

esp_err_t splash_screen_display(void)
{
    return display_join_screen(get_setup_ap_password());
}

esp_err_t splash_screen_display_hotspot(void)
{
    return display_join_screen(config_manager_get_hotspot_password());
}

esp_err_t splash_screen_display_setup_complete(const char *hostname)
{
    char url[128];
    snprintf(url, sizeof(url), "http://%s.local", hostname);

    ESP_LOGI(TAG, "Generating web UI QR code for: %s", url);
    esp_err_t err = qr_generate(url, ESP_QRCODE_ECC_MED, SETUP_COMPLETE_QR_X, SETUP_COMPLETE_QR_Y,
                                SETUP_COMPLETE_QR_SIZE);
    return err == ESP_OK ? show_screen(setup_complete_epdgz_start, setup_complete_epdgz_end, true,
                                       "setup complete")
                         : err;
}

esp_err_t splash_screen_display_wifi_rejected(void)
{
    return show_screen(wifi_rejected_epdgz_start, wifi_rejected_epdgz_end, false,
                       "Wi-Fi password rejected");
}

esp_err_t splash_screen_display_hotspot_complete(void)
{
    return show_screen(hotspot_complete_epdgz_start, hotspot_complete_epdgz_end, false,
                       "hotspot setup complete");
}
