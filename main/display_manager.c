#include "display_manager.h"

#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "GUI_BMPfile.h"
#include "GUI_ColorMap.h"
#include "GUI_EPDGZfile.h"
#include "GUI_PNGfile.h"
#include "GUI_Paint.h"
#include "GUI_RawBuffer.h"
#include "album_manager.h"
#include "board_hal.h"
#include "config.h"
#include "config_manager.h"
#include "display_flow.h"
#include "display_type.h"
#include "epaper.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "frame_stream.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "heap_log.h"
#include "image_pick.h"
#include "image_routes.h"
#include "nvs.h"
#include "processing_settings.h"
#include "random_rotation.h"
#include "storage.h"
#include "utils.h"
#include "zlib.h"

static const char *TAG = "display_manager";
#define NVS_LAST_IMAGE_KEY "last_image"

// Streamed processing plus a panel refresh can hold the mutex for a minute or
// more; waiters queue for it instead of failing spuriously.
#define DISPLAY_LOCK_TIMEOUT_MS (120 * 1000)

// Without PSRAM there is no room for a frame buffer next to WiFi and TLS: every
// frame goes row by row into the panel controller's own memory (frame_stream.c)
#if CONFIG_SPIRAM
#define DISPLAY_STREAM_TO_PANEL 0
#else
#define DISPLAY_STREAM_TO_PANEL 1
#endif

// Grayscale panels take intensity nibbles (0=black..15=white), not Spectra
// ink indices.
static bool display_is_grayscale(void)
{
    return display_type_is_gray(BOARD_HAL_DISPLAY_TYPE);
}

static UWORD display_white_color(void)
{
    return display_is_grayscale() ? 0xF : EPD_7IN3E_WHITE;
}

static SemaphoreHandle_t display_mutex = NULL;
static char current_image[64] = {0};
// Another screen (the hotspot's join QR) is on the panel instead of a picture
static volatile bool s_overdrawn = false;
static char last_displayed_image[256] = {0};

#if !DISPLAY_STREAM_TO_PANEL
static uint8_t *epd_image_buffer = NULL;
static uint32_t image_buffer_size;
#endif

static void load_last_displayed_image(void)
{
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle) == ESP_OK) {
        size_t len = sizeof(last_displayed_image);
        if (nvs_get_str(nvs_handle, NVS_LAST_IMAGE_KEY, last_displayed_image, &len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded last displayed image: %s", last_displayed_image);
        } else {
            last_displayed_image[0] = '\0';
        }
        nvs_close(nvs_handle);
    }
}

static void save_last_displayed_image(const char *filename)
{
    if (filename == NULL) {
        return;
    }

    strncpy(last_displayed_image, filename, sizeof(last_displayed_image) - 1);
    last_displayed_image[sizeof(last_displayed_image) - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_LAST_IMAGE_KEY, last_displayed_image);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Saved last displayed image: %s", last_displayed_image);
}

#if !DISPLAY_STREAM_TO_PANEL
// Every picture or clear this module puts on the panel goes through here
static bool display_panel(void)
{
    if (!epaper_display(epd_image_buffer)) {
        ESP_LOGE(TAG, "Panel refresh failed");
        return false;
    }
    s_overdrawn = false;
    return true;
}
#endif

static void create_image_link(const char *target_path)
{
    FILE *fp = fopen(CURRENT_IMAGE_LINK, "w");
    if (fp) {
        fprintf(fp, "%s", target_path);
        fclose(fp);
        ESP_LOGD(TAG, "Created link file pointing to: %s", target_path);
    } else {
        ESP_LOGE(TAG, "Failed to create link file");
    }
}

esp_err_t display_manager_init(void)
{
    display_mutex = xSemaphoreCreateMutex();
    if (!display_mutex) {
        ESP_LOGE(TAG, "Failed to create display mutex");
        return ESP_FAIL;
    }

#if !DISPLAY_STREAM_TO_PANEL
    image_buffer_size = ((BOARD_HAL_DISPLAY_WIDTH % 2 == 0) ? (BOARD_HAL_DISPLAY_WIDTH / 2)
                                                            : (BOARD_HAL_DISPLAY_WIDTH / 2 + 1)) *
                        BOARD_HAL_DISPLAY_HEIGHT;
    epd_image_buffer = (uint8_t *) heap_caps_malloc(image_buffer_size, MALLOC_CAP_SPIRAM);
    if (!epd_image_buffer) {
        ESP_LOGE(TAG, "Failed to allocate image buffer");
        return ESP_FAIL;
    }

    display_manager_initialize_paint();
#endif

    ESP_LOGI(TAG, "Display manager initialized");
    return ESP_OK;
}

void display_manager_initialize_paint(void)
{
#if !DISPLAY_STREAM_TO_PANEL
    Paint_NewImage(epd_image_buffer, BOARD_HAL_DISPLAY_WIDTH, BOARD_HAL_DISPLAY_HEIGHT,
                   config_manager_get_display_rotation_deg() % 360, display_white_color());
    Paint_SetScale(display_is_grayscale() ? 16 : 6);
    Paint_SelectImage(epd_image_buffer);
#endif
}

typedef struct {
    frame_rect_t rects[FRAME_STREAM_MAX_RECTS];
    int count;
} badge_t;

// Add a rectangle given in viewer space, both corners inclusive. Rotated,
// viewer (x, y) maps to native (width - 1 - y, x), as in image_processor.
static void badge_add(badge_t *badge, bool rotated, int x0, int y0, int x1, int y1, UWORD color)
{
    frame_rect_t rect = {x0, y0, x1, y1, (uint8_t) color};
    if (rotated) {
        const int w = BOARD_HAL_DISPLAY_WIDTH;
        rect = (frame_rect_t){w - 1 - y1, x0, w - 1 - y0, x1, (uint8_t) color};
    }
    if (badge->count < FRAME_STREAM_MAX_RECTS) {
        badge->rects[badge->count++] = rect;
    }
}

// A depleted battery icon in the top-right corner, or nothing. Drawn after any
// album snapshot is saved, so a saved frame never carries it.
static badge_t low_battery_badge(void)
{
    badge_t badge = {0};
#ifdef LOW_BATTERY_BADGE_DEMO_PERCENT
    // Build with EXTRA_CPPFLAGS=-DLOW_BATTERY_BADGE_DEMO_PERCENT=12 to see it on USB.
    int percent = LOW_BATTERY_BADGE_DEMO_PERCENT;
#else
    if (!config_manager_get_low_battery_indicator()) {
        return badge;
    }
    if (!board_hal_is_battery_connected() || board_hal_is_usb_connected() ||
        board_hal_is_charging()) {
        return badge;
    }
    int percent = board_hal_get_battery_percent();
    if (percent < 0 || percent > 100 || percent > config_manager_get_low_battery_threshold()) {
        return badge;
    }
#endif
    ESP_LOGI(TAG, "Battery at %d%%, drawing low battery badge", percent);

    // Lay out in the viewer's space; the picture is rotated into the buffer when
    // the orientation differs from the panel's native layout.
    const int width = BOARD_HAL_DISPLAY_WIDTH;
    const int height = BOARD_HAL_DISPLAY_HEIGHT;
    const bool rotated = (width > height) != (config_manager_get_display_orientation() ==
                                              DISPLAY_ORIENTATION_LANDSCAPE);
    const int view_w = rotated ? height : width;
    const int view_h = rotated ? width : height;

    // Double the size on panels whose shorter side is 960 or more.
    const int u = (view_w < view_h ? view_w : view_h) >= 960 ? 2 : 1;
    const UWORD white = display_white_color();
    const UWORD black = display_is_grayscale() ? 0x0 : EPD_7IN3E_BLACK;
    const UWORD alert = display_is_grayscale() ? 0x0 : EPD_7IN3E_RED;

    const int pad = 10 * u;
    const int margin = 16 * u;
    const int icon_w = 48 * u;
    const int icon_h = 24 * u;
    const int nub_w = 5 * u;
    const int nub_h = 10 * u;
    const int stroke = 2 * u;
    const int box_w = pad + icon_w + nub_w + pad;
    const int box_h = icon_h + 2 * pad;
    if (box_w + 2 * margin > view_w || box_h + 2 * margin > view_h) {
        return badge;
    }
    const int x0 = view_w - margin - box_w;
    const int y0 = margin;

    // White card behind the icon so it reads on any picture
    badge_add(&badge, rotated, x0, y0, x0 + box_w - 1, y0 + box_h - 1, white);

    // Depleted battery: outline, terminal nub and a thin sliver of charge
    const int ix = x0 + pad;
    const int iy = y0 + pad;
    const int ix1 = ix + icon_w - 1;
    const int iy1 = iy + icon_h - 1;
    badge_add(&badge, rotated, ix, iy, ix1, iy + stroke - 1, black);
    badge_add(&badge, rotated, ix, iy1 - stroke + 1, ix1, iy1, black);
    badge_add(&badge, rotated, ix, iy, ix + stroke - 1, iy1, black);
    badge_add(&badge, rotated, ix1 - stroke + 1, iy, ix1, iy1, black);
    badge_add(&badge, rotated, ix1 + 1, iy + (icon_h - nub_h) / 2, ix1 + nub_w,
              iy + (icon_h + nub_h) / 2 - 1, black);
    const int inset = 5 * u;
    badge_add(&badge, rotated, ix + inset, iy + inset, ix + inset + 6 * u - 1, iy1 - inset, alert);
    return badge;
}

esp_err_t display_manager_lock(void)
{
    if (!display_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t display_manager_try_lock(void)
{
    if (!display_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    return xSemaphoreTake(display_mutex, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void display_manager_unlock(void)
{
    xSemaphoreGive(display_mutex);
}

#if !DISPLAY_STREAM_TO_PANEL

static void draw_low_battery_badge(void)
{
    badge_t badge = low_battery_badge();
    for (int i = 0; i < badge.count; i++) {
        const frame_rect_t *r = &badge.rects[i];
        Paint_DrawRectangle(r->x0, r->y0, r->x1, r->y1, r->color, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    }
}

esp_err_t display_manager_show_image(const char *filename)
{
    if (!filename || strlen(filename) == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGI(TAG, "Displaying image: %s", filename);
    heap_log(TAG, "before display");

    ESP_LOGI(TAG, "Clearing display buffer");
    Paint_Clear(display_white_color());

    const char *ext = strrchr(filename, '.');
    bool is_png = (ext != NULL && strcasecmp(ext, ".png") == 0);
    bool is_epdgz = (ext != NULL && strcasecmp(ext, ".epdgz") == 0);

    if (is_epdgz) {
        ESP_LOGI(TAG, "Reading EPDGZ file into buffer");
        if (GUI_ReadEPDGZ(filename) != 0) {
            ESP_LOGE(TAG, "Failed to read EPDGZ file");
            xSemaphoreGive(display_mutex);
            return ESP_FAIL;
        }
        // Adapt a picture stored for another panel color model, only on boards
        // that have both (a dark 16-level picture would pass for inks).
        size_t panel_count = 0;
        const epaper_panel_t *const *panels = board_hal_get_panels(&panel_count);
        if (epaper_panels_mix_color_models(panels, panel_count) &&
            display_type_adapt_stored(epd_image_buffer, image_buffer_size,
                                      BOARD_HAL_DISPLAY_TYPE)) {
            ESP_LOGW(TAG, "%s was made for another panel; shown as best it can be", filename);
        }
    } else if (is_png) {
        ESP_LOGI(TAG, "Reading PNG file into buffer");
        UBYTE result = display_is_grayscale() ? GUI_ReadPng_Gray16(filename, 0, 0)
                                              : GUI_ReadPng_RGB_6Color(filename, 0, 0);
        if (result != 0) {
            ESP_LOGE(TAG, "Failed to read PNG file");
            xSemaphoreGive(display_mutex);
            return ESP_FAIL;
        }
    } else {
        ESP_LOGI(TAG, "Reading BMP file into buffer");
        UBYTE result = display_is_grayscale() ? GUI_ReadBmp_RGB_Gray16(filename, 0, 0)
                                              : GUI_ReadBmp_RGB_6Color(filename, 0, 0);
        if (result != 0) {
            ESP_LOGE(TAG, "Failed to read BMP file");
            xSemaphoreGive(display_mutex);
            return ESP_FAIL;
        }
    }

    ESP_LOGI(TAG, "Starting e-paper display update (this takes ~30 seconds)");
    heap_log(TAG, "before epaper_display");

    draw_low_battery_badge();

    ESP_LOGI(TAG, "Calling epaper_display...");
    if (!display_panel()) {
        xSemaphoreGive(display_mutex);
        return DISPLAY_ERR_PANEL;
    }
    ESP_LOGI(TAG, "epaper_display returned successfully");

    ESP_LOGI(TAG, "E-paper display update complete");
    heap_log(TAG, "after display");

    strncpy(current_image, filename, sizeof(current_image) - 1);

    create_image_link(filename);
    ESP_LOGD(TAG, "Created link to: %s", filename);

    xSemaphoreGive(display_mutex);

    ESP_LOGI(TAG, "Image displayed successfully");
    return ESP_OK;
}

esp_err_t display_manager_show_rgb_buffer(const uint8_t *rgb_buffer, int width, int height)
{
    if (!rgb_buffer || width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGI(TAG, "Displaying RGB buffer: %dx%d", width, height);
    heap_log(TAG, "before display");

    ESP_LOGI(TAG, "Clearing display buffer");
    Paint_Clear(display_white_color());

    ESP_LOGI(TAG, "Painting RGB buffer to display");
    UBYTE result = display_is_grayscale()
                       ? GUI_DisplayRGBBuffer_Gray16(rgb_buffer, width, height, 0, 0)
                       : GUI_DisplayRGBBuffer_6Color(rgb_buffer, width, height, 0, 0);
    if (result != 0) {
        ESP_LOGE(TAG, "Failed to paint RGB buffer");
        xSemaphoreGive(display_mutex);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Starting e-paper display update (this takes ~30 seconds)");
    heap_log(TAG, "before epaper_display");

    draw_low_battery_badge();

    ESP_LOGI(TAG, "Calling epaper_display...");
    if (!display_panel()) {
        xSemaphoreGive(display_mutex);
        return DISPLAY_ERR_PANEL;
    }
    ESP_LOGI(TAG, "epaper_display returned successfully");

    ESP_LOGI(TAG, "E-paper display update complete");
    heap_log(TAG, "after display");

    current_image[0] = '\0';

    xSemaphoreGive(display_mutex);

    ESP_LOGI(TAG, "RGB buffer displayed successfully");
    return ESP_OK;
}

esp_err_t display_manager_begin_rgb_stream(const display_publish_t *pub)
{
    (void) pub;  // the finished buffer is saved at the end
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Beginning streamed RGB display");
    Paint_Clear(display_white_color());
    return ESP_OK;
}

esp_err_t display_manager_push_rgb_row(int y, const uint8_t *rgb_row, int width)
{
    if (!rgb_row) {
        return ESP_ERR_INVALID_ARG;
    }
    if (y >= Paint.Height) {
        return ESP_OK;
    }

    GUI_RGBMapFn map_rgb = display_is_grayscale() ? GUI_RGBToGray16 : GUI_RGBToSpectra6;
    for (int x = 0; x < width && x < Paint.Width; x++) {
        const uint8_t *p = &rgb_row[x * 3];
        Paint_SetPixel(x, y, map_rgb(p[0], p[1], p[2]));
    }
    return ESP_OK;
}

// deflate wants ~260 KB of state; keep it out of internal RAM
static voidpf zalloc_psram(voidpf opaque, uInt items, uInt size)
{
    (void) opaque;
    return heap_caps_malloc((size_t) items * size, MALLOC_CAP_SPIRAM);
}

static void zfree_psram(voidpf opaque, voidpf address)
{
    (void) opaque;
    heap_caps_free(address);
}

// Save the frame as .epdgz in logical coordinates, the way GUI_ReadEPDGZ replays
// it (Paint_GetPixel undoes the rotation/mirror). Rotation is limited to 0/180
// (apply_config_from_json) so the row stride is fixed.
static esp_err_t display_save_frame_epdgz(const char *path)
{
    const int width = Paint.Width;
    const int height = Paint.Height;
    const size_t row_bytes = ((size_t) width + 1) / 2;
    const size_t chunk = 4096;

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open %s for writing", path);
        return ESP_FAIL;
    }

    uint8_t *row = (uint8_t *) heap_caps_malloc(row_bytes, MALLOC_CAP_SPIRAM);
    uint8_t *out = (uint8_t *) heap_caps_malloc(chunk, MALLOC_CAP_SPIRAM);

    z_stream strm = {0};
    strm.zalloc = zalloc_psram;
    strm.zfree = zfree_psram;
    // windowBits 15+16 selects the gzip wrapper the reader expects
    bool zready = row && out &&
                  deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8,
                               Z_DEFAULT_STRATEGY) == Z_OK;

    esp_err_t err = zready ? ESP_OK : ESP_ERR_NO_MEM;

    for (int y = 0; y < height && err == ESP_OK; y++) {
        for (int x = 0; x < width; x += 2) {
            UBYTE p1 = Paint_GetPixel(x, y);
            UBYTE p2 = (x + 1 < width) ? Paint_GetPixel(x + 1, y) : 0;
            row[x / 2] = (UBYTE) ((p1 << 4) | p2);
        }

        strm.next_in = row;
        strm.avail_in = row_bytes;
        int flush = (y == height - 1) ? Z_FINISH : Z_NO_FLUSH;
        do {
            strm.next_out = out;
            strm.avail_out = chunk;
            if (deflate(&strm, flush) == Z_STREAM_ERROR) {
                err = ESP_FAIL;
                break;
            }
            size_t have = chunk - strm.avail_out;
            if (have > 0 && fwrite(out, 1, have, fp) != have) {
                ESP_LOGE(TAG, "Failed to write frame snapshot");
                err = ESP_FAIL;
                break;
            }
        } while (strm.avail_out == 0);

        // Let the IDLE task feed the watchdog
        if ((y & 63) == 0) {
            vTaskDelay(1);
        }
    }

    if (zready) {
        deflateEnd(&strm);
    }
    if (row) {
        heap_caps_free(row);
    }
    if (out) {
        heap_caps_free(out);
    }
    // Buffered writes can surface a full-disk error only at close
    if (fclose(fp) != 0 && err == ESP_OK) {
        ESP_LOGE(TAG, "Failed to finalize frame snapshot");
        err = ESP_FAIL;
    }

    if (err != ESP_OK) {
        unlink(path);
    } else {
        ESP_LOGI(TAG, "Saved frame snapshot: %s", path);
    }
    return err;
}

esp_err_t display_manager_push_rgb_column(int x, const uint8_t *rgb_col, int height)
{
    if (!rgb_col) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x >= Paint.Width) {
        return ESP_OK;
    }

    GUI_RGBMapFn map_rgb = display_is_grayscale() ? GUI_RGBToGray16 : GUI_RGBToSpectra6;
    for (int y = 0; y < height && y < Paint.Height; y++) {
        const uint8_t *p = &rgb_col[y * 3];
        Paint_SetPixel(x, y, map_rgb(p[0], p[1], p[2]));
    }
    return ESP_OK;
}

esp_err_t display_manager_end_rgb_stream(bool show, const display_publish_t *pub)
{
    esp_err_t result = ESP_OK;

    if (show) {
        const char *record = pub ? pub->display_name : NULL;

        // Snapshot before the badge goes on
        if (pub && pub->save_path && display_save_frame_epdgz(pub->save_path) != ESP_OK) {
            // Publish the fallback name instead so the link never points at a
            // missing album entry
            ESP_LOGE(TAG, "Failed to save frame snapshot to %s", pub->save_path);
            record = pub->fallback_name;
            result = ESP_ERR_NOT_FINISHED;
        }

        draw_low_battery_badge();

        ESP_LOGI(TAG, "Starting e-paper display update (this takes ~30 seconds)");
        if (!display_panel()) {
            xSemaphoreGive(display_mutex);
            return DISPLAY_ERR_PANEL;
        }
        ESP_LOGI(TAG, "E-paper display update complete");

        if (record) {
            // Under the mutex so it cannot race a queued display
            strncpy(current_image, record, sizeof(current_image) - 1);
            create_image_link(record);
        } else {
            // Don't keep reporting the previous image
            current_image[0] = '\0';
            unlink(CURRENT_IMAGE_LINK);
        }
    }

    xSemaphoreGive(display_mutex);
    return result;
}

esp_err_t display_manager_clear(void)
{
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        return ESP_FAIL;
    }

    epaper_clear(epd_image_buffer, EPD_7IN3E_WHITE);
    if (!display_panel()) {
        xSemaphoreGive(display_mutex);
        return DISPLAY_ERR_PANEL;
    }

    // So the API returns 404
    unlink(CURRENT_IMAGE_LINK);
    current_image[0] = '\0';
    save_last_displayed_image("");

    xSemaphoreGive(display_mutex);
    return ESP_OK;
}

esp_err_t display_manager_show_calibration(void)
{
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex for calibration");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Displaying calibration pattern");

    display_manager_initialize_paint();

    // Grayscale panels get a step wedge of the levels they show
    if (display_is_grayscale()) {
        Paint_DrawGrayscaleCalibrationPattern(display_type_gray_levels(BOARD_HAL_DISPLAY_TYPE));
    } else {
        Paint_DrawCalibrationPattern();
    }

    bool shown = display_panel();

    xSemaphoreGive(display_mutex);

    if (!shown) {
        return DISPLAY_ERR_PANEL;
    }
    ESP_LOGI(TAG, "Calibration pattern displayed successfully");
    return ESP_OK;
}

// Turn a packed row around: its last pixel first. Every panel has an even width.
static void reverse_row(uint8_t *row, size_t n)
{
    for (size_t i = 0; i < (n + 1) / 2; i++) {
        const uint8_t first = row[i], last = row[n - 1 - i];
        row[i] = (uint8_t) (last << 4 | last >> 4);
        row[n - 1 - i] = (uint8_t) (first << 4 | first >> 4);
    }
}

esp_err_t display_manager_show_rows(display_row_fill_fn fill, void *ctx)
{
    const size_t row_bytes = frame_stream_row_bytes();
    const int h = BOARD_HAL_DISPLAY_HEIGHT;
    const bool turned = config_manager_get_display_rotation_deg() == 180;
    for (int y = 0; y < h; y++) {
        uint8_t *row = epd_image_buffer + (size_t) (turned ? h - 1 - y : y) * row_bytes;
        esp_err_t err = fill(ctx, y, row);
        if (err != ESP_OK) {
            return err;
        }
        if (turned) {
            reverse_row(row, row_bytes);
        }
    }
    return epaper_display(epd_image_buffer) ? ESP_OK : DISPLAY_ERR_PANEL;
}

#else   // DISPLAY_STREAM_TO_PANEL

// Start a picture: in the configured rotation, with the low battery badge
static esp_err_t begin_picture(const char *snapshot_path)
{
    badge_t badge = low_battery_badge();
    return frame_stream_begin(snapshot_path, config_manager_get_display_rotation_deg() == 180,
                              badge.rects, badge.count);
}

// End a picture or clear; whatever screen was drawn over the last one is gone
static esp_err_t end_picture(bool refresh, esp_err_t *snapshot_err)
{
    esp_err_t err = frame_stream_end(refresh, snapshot_err);
    if (refresh && err == ESP_OK) {
        s_overdrawn = false;
    }
    return err;
}

static esp_err_t show_file(const char *filename)
{
    esp_err_t err = begin_picture(NULL);
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t sent = frame_stream_send_file(filename);
    err = end_picture(sent == ESP_OK, NULL);
    return sent == ESP_OK ? err : ESP_FAIL;
}

esp_err_t display_manager_show_image(const char *filename)
{
    if (!filename || strlen(filename) == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGI(TAG, "Displaying image: %s", filename);
    heap_log(TAG, "before display");
    esp_err_t err = show_file(filename);
    heap_log(TAG, "after display");
    if (err == ESP_OK) {
        strncpy(current_image, filename, sizeof(current_image) - 1);
        create_image_link(filename);
    } else {
        ESP_LOGE(TAG, "Failed to display %s: %s", filename, esp_err_to_name(err));
    }

    xSemaphoreGive(display_mutex);
    return err;
}

esp_err_t display_manager_show_rgb_buffer(const uint8_t *rgb_buffer, int width, int height)
{
    if (!rgb_buffer || width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = begin_picture(NULL);
    if (err == ESP_OK) {
        for (int y = 0; y < height; y++) {
            frame_stream_send_rgb_row(rgb_buffer + (size_t) y * width * 3, width);
        }
        err = end_picture(true, NULL);
    }
    if (err == ESP_OK) {
        current_image[0] = '\0';
    }

    xSemaphoreGive(display_mutex);
    return err;
}

esp_err_t display_manager_begin_rgb_stream(const display_publish_t *pub)
{
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Beginning streamed RGB display");
    esp_err_t err = begin_picture(pub ? pub->save_path : NULL);
    if (err != ESP_OK) {
        xSemaphoreGive(display_mutex);
    }
    return err;
}

esp_err_t display_manager_push_rgb_row(int y, const uint8_t *rgb_row, int width)
{
    if (!rgb_row) {
        return ESP_ERR_INVALID_ARG;
    }
    if (y >= BOARD_HAL_DISPLAY_HEIGHT) {
        return ESP_OK;
    }
    if (y < frame_stream_rows_sent()) {
        ESP_LOGE(TAG, "Row %d arrived after row %d", y, frame_stream_rows_sent() - 1);
        return ESP_ERR_INVALID_STATE;
    }
    while (frame_stream_rows_sent() < y) {
        frame_stream_send_row();
    }
    frame_stream_send_rgb_row(rgb_row, width);
    return ESP_OK;
}

esp_err_t display_manager_push_rgb_column(int x, const uint8_t *rgb_col, int height)
{
    // The panel takes whole rows. Only a picture turned by 90 degrees into the
    // panel's layout comes in columns.
    ESP_LOGE(TAG, "A picture can't be turned by 90 degrees without PSRAM");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t display_manager_end_rgb_stream(bool show, const display_publish_t *pub)
{
    esp_err_t snap_err;
    esp_err_t result = end_picture(show, &snap_err);

    if (show && result == ESP_OK) {
        const char *record = pub ? pub->display_name : NULL;
        if (pub && pub->save_path && snap_err != ESP_OK) {
            // Publish the fallback name instead so the link never points at a
            // missing album entry
            ESP_LOGE(TAG, "Failed to save frame snapshot to %s", pub->save_path);
            record = pub->fallback_name;
            result = ESP_ERR_NOT_FINISHED;
        }
        if (record) {
            strncpy(current_image, record, sizeof(current_image) - 1);
            create_image_link(record);
        } else {
            current_image[0] = '\0';
            unlink(CURRENT_IMAGE_LINK);
        }
    }

    xSemaphoreGive(display_mutex);
    return result;
}

esp_err_t display_manager_clear(void)
{
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        return ESP_FAIL;
    }

    // The rows not sent come out white
    esp_err_t err = frame_stream_begin(NULL, false, NULL, 0);
    if (err == ESP_OK) {
        err = end_picture(true, NULL);
    }
    if (err == ESP_OK) {
        // So the API returns 404
        unlink(CURRENT_IMAGE_LINK);
        current_image[0] = '\0';
        save_last_displayed_image("");
    }

    xSemaphoreGive(display_mutex);
    return err;
}

esp_err_t display_manager_show_calibration(void)
{
    if (xSemaphoreTake(display_mutex, pdMS_TO_TICKS(DISPLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire display mutex for calibration");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Displaying calibration pattern");
    const int w = BOARD_HAL_DISPLAY_WIDTH;
    const int h = BOARD_HAL_DISPLAY_HEIGHT;
    const int levels = display_type_gray_levels(BOARD_HAL_DISPLAY_TYPE);
    esp_err_t err =
        frame_stream_begin(NULL, config_manager_get_display_rotation_deg() == 180, NULL, 0);
    if (err == ESP_OK) {
        for (int y = 0; y < h; y++) {
            uint8_t *row = frame_stream_row();
            for (int x = 0; x < w; x++) {
                frame_stream_set_pixel(
                    row, x,
                    levels ? Paint_GrayscaleCalibrationPatternColor(x, y, w, h, levels)
                           : Paint_CalibrationPatternColor(x, y, w, h));
            }
            frame_stream_send_row();
        }
        err = end_picture(true, NULL);
    }

    xSemaphoreGive(display_mutex);
    return err;
}

esp_err_t display_manager_show_rows(display_row_fill_fn fill, void *ctx)
{
    esp_err_t err =
        frame_stream_begin(NULL, config_manager_get_display_rotation_deg() == 180, NULL, 0);
    if (err != ESP_OK) {
        return err;
    }
    for (int y = 0; y < BOARD_HAL_DISPLAY_HEIGHT && err == ESP_OK; y++) {
        err = fill(ctx, y, frame_stream_row());
        if (err == ESP_OK) {
            frame_stream_send_row();
        }
    }
    esp_err_t shown = frame_stream_end(err == ESP_OK, NULL);
    return err != ESP_OK ? err : shown;
}
#endif  // DISPLAY_STREAM_TO_PANEL

bool display_manager_is_busy(void)
{
    if (xSemaphoreTake(display_mutex, 0) == pdTRUE) {
        xSemaphoreGive(display_mutex);
        return false;
    }
    return true;
}

const char *display_manager_get_current_image(void)
{
    return current_image;
}

void display_manager_note_overdrawn(void)
{
    s_overdrawn = true;
}

bool display_manager_is_overdrawn(void)
{
    return s_overdrawn;
}

static bool read_current_link(char *path, size_t size)
{
    FILE *fp = fopen(CURRENT_IMAGE_LINK, "r");
    if (!fp) {
        return false;
    }
    bool read = fgets(path, size, fp) != NULL;
    fclose(fp);
    path[strcspn(path, "\n")] = '\0';
    return read;
}

void display_manager_note_moved(const char *from_path, const char *to_path)
{
    // FAT ignores case: the picture may have been shown under another spelling
    bool ignore_case = storage_get_type() == STORAGE_TYPE_SDCARD;
    char linked[512] = {0};
    if (read_current_link(linked, sizeof(linked)) &&
        image_routes_record_after_move(linked, from_path, to_path, ignore_case)) {
        strncpy(current_image, to_path, sizeof(current_image) - 1);
        create_image_link(to_path);
    }
    // Random rotation skips the picture it showed last
    if (last_displayed_image[0] == '\0') {
        load_last_displayed_image();
    }
    if (image_routes_record_after_move(last_displayed_image, from_path, to_path, ignore_case)) {
        save_last_displayed_image(to_path);
    }
}

esp_err_t display_manager_show_last(void)
{
    char path[512] = {0};
    if (!read_current_link(path, sizeof(path))) {
        return ESP_ERR_NOT_FOUND;
    }
    if (display_flow_replayable(path)) {
        return display_manager_show_image(path);
    }
    // A pushed PNG or JPEG keeps only its original: processed again. The link
    // never names the thumbnail kept beside a pushed EPDGZ.
    image_format_t format;
    const char *source = display_flow_reprocessable(path, &format);
    if (source) {
        // Published under its own name, so the link stays for the next time
        display_publish_t pub = {.display_name = path};
        return display_flow_stream_file(source, format,
                                        processing_settings_get_dithering_algorithm(), &pub, false);
    }
    return ESP_ERR_NOT_FOUND;
}

// Whether a picture was drawn
static bool rotate_sequential(char **enabled_albums, int album_count)
{
    ESP_LOGI(TAG, "Sequential rotation mode");
    int32_t last_idx = config_manager_get_last_index();
    int32_t target_idx = last_idx + 1;
    int32_t current_idx = 0;
    char first_image[512] = {0};
    bool found_target = false;

    for (int i = 0; i < album_count; i++) {
        char album_path[256];
        if (album_manager_get_album_path(enabled_albums[i], album_path, sizeof(album_path)) !=
            ESP_OK) {
            continue;  // a name saved before album_name_is_valid(); never a path
        }

        DIR *dir = opendir(album_path);
        if (!dir) {
            continue;
        }

        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type == DT_REG) {
                if (entry->d_name[0] == '.' && entry->d_name[1] == '_') {
                    continue;
                }

                const char *ext = strrchr(entry->d_name, '.');
                if (ext && (strcasecmp(ext, ".bmp") == 0 || strcasecmp(ext, ".png") == 0 ||
                            strcasecmp(ext, ".epdgz") == 0)) {
                    char fullpath[512];
                    snprintf(fullpath, sizeof(fullpath), "%s/%s", album_path, entry->d_name);
                    ESP_LOGD(TAG, "  Found image [%ld]: %s", (long) current_idx, fullpath);

                    // In case we need to wrap
                    if (first_image[0] == '\0') {
                        strncpy(first_image, fullpath, sizeof(first_image) - 1);
                    }

                    if (current_idx == target_idx) {
                        ESP_LOGI(TAG, "Found target index %ld: %s", (long) target_idx, fullpath);
                        esp_err_t shown = display_manager_show_image(fullpath);
                        if (shown == ESP_ERR_TIMEOUT || shown == DISPLAY_ERR_PANEL) {
                            // Another file won't fix a busy or failed panel
                            ESP_LOGE(TAG, "Display unavailable; giving up this rotation");
                            closedir(dir);
                            return false;
                        }
                        if (shown != ESP_OK) {
                            // E.g. a transient SD read glitch: the next image
                            // found becomes the target instead.
                            ESP_LOGW(TAG, "Failed to display %s, trying the next image instead",
                                     fullpath);
                            target_idx++;
                            current_idx++;
                            continue;
                        }
                        save_last_displayed_image(fullpath);
                        config_manager_set_last_index(target_idx);
                        found_target = true;
                        closedir(dir);
                        return true;
                    }
                    current_idx++;
                }
            }
        }
        closedir(dir);
    }

    ESP_LOGI(
        TAG,
        "Sequential rotation finished traversal. current_idx=%ld, target_idx=%ld, found_target=%d",
        (long) current_idx, (long) target_idx, found_target);

    // Past the end (or the list shrank): wrap around
    if (!found_target) {
        if (first_image[0] != '\0') {
            ESP_LOGI(TAG, "Wrapping around to start. Displaying: %s", first_image);
            if (display_manager_show_image(first_image) == ESP_OK) {
                save_last_displayed_image(first_image);
                config_manager_set_last_index(0);
                return true;
            } else {
                ESP_LOGE(TAG, "Failed to display %s on wrap-around; giving up for this rotation",
                         first_image);
            }
        } else {
            ESP_LOGW(TAG, "No images found in any enabled albums.");
        }
    }
    return false;
}

// Offer every image in the enabled albums to the picker, in directory order
static void offer_album_images(char **enabled_albums, int album_count, image_pick_t *pick)
{
    char fullpath[IMAGE_PICK_PATH_MAX];
    for (int i = 0; i < album_count; i++) {
        char album_path[256];
        if (album_manager_get_album_path(enabled_albums[i], album_path, sizeof(album_path)) !=
            ESP_OK) {
            continue;  // a name saved before album_name_is_valid(); never a path
        }

        DIR *dir = opendir(album_path);
        if (!dir) {
            ESP_LOGW(TAG, "Failed to open album: %s", enabled_albums[i]);
            continue;
        }

        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type != DT_REG) {
                continue;
            }
            if (entry->d_name[0] == '.' && entry->d_name[1] == '_') {
                continue;
            }
            const char *ext = strrchr(entry->d_name, '.');
            if (ext && (strcasecmp(ext, ".bmp") == 0 || strcasecmp(ext, ".png") == 0 ||
                        strcasecmp(ext, ".epdgz") == 0)) {
                snprintf(fullpath, sizeof(fullpath), "%s/%s", album_path, entry->d_name);
                image_pick_offer(pick, fullpath, esp_random());
            }
        }
        closedir(dir);
    }
}

typedef struct {
    char **names;
    int count;
} enabled_albums_t;

static void offer_enabled_albums(image_pick_t *pick, void *ctx)
{
    enabled_albums_t *albums = ctx;
    offer_album_images(albums->names, albums->count, pick);
}

static random_show_result_t show_for_rotation(const char *path, void *ctx)
{
    (void) ctx;
    esp_err_t err = display_manager_show_image(path);
    if (err == ESP_OK) {
        return RANDOM_SHOWN;
    }
    return (err == ESP_ERR_TIMEOUT || err == DISPLAY_ERR_PANEL) ? RANDOM_PANEL_DOWN
                                                                : RANDOM_IMAGE_FAILED;
}

static bool rotate_random(char **enabled_albums, int album_count)
{
    ESP_LOGI(TAG, "Random rotation mode");

    if (last_displayed_image[0] == '\0') {
        load_last_displayed_image();
    }

    char *shown = malloc(IMAGE_PICK_PATH_MAX);
    if (!shown) {
        ESP_LOGE(TAG, "Failed to allocate random rotation state");
        return false;
    }
    enabled_albums_t albums = {.names = enabled_albums, .count = album_count};
    random_rotation_t rotation = {
        .history_path = SHOWN_HISTORY_PATH,
        .panel_image = last_displayed_image,
        .offer_all = offer_enabled_albums,
        .show = show_for_rotation,
        .ctx = &albums,
    };
    bool drawn = random_rotation_run(&rotation, shown);
    if (drawn) {
        save_last_displayed_image(shown);
    }
    free(shown);
    return drawn;
}

bool display_manager_rotate_from_storage(bool sequential)
{
    if (!config_manager_get_auto_rotate()) {
        ESP_LOGI(TAG, "Manual rotation triggered (auto-rotate is disabled)");
    } else {
        ESP_LOGI(TAG, "Rotating from storage");
    }

    if (!storage_has_persistent_storage()) {
        ESP_LOGI(TAG, "Storage not mounted - skipping rotation");
        return false;
    }

    char **enabled_albums = NULL;
    int album_count = 0;
    if (album_manager_get_enabled_albums(&enabled_albums, &album_count) != ESP_OK ||
        album_count == 0) {
        ESP_LOGW(TAG, "No enabled albums for auto-rotate");
        return false;
    }

    ESP_LOGD(TAG, "Collecting images from %d enabled album(s)", album_count);
    for (int i = 0; i < album_count; i++) {
        ESP_LOGD(TAG, "  Enabled album[%d]: %s", i, enabled_albums[i]);
    }

    // An album that can't be opened is skipped, never disabled: a card that
    // didn't answer looks like a deleted album (#195)
    bool drawn = sequential ? rotate_sequential(enabled_albums, album_count)
                            : rotate_random(enabled_albums, album_count);

    album_manager_free_album_list(enabled_albums, album_count);
    ESP_LOGI(TAG, "Rotation complete");
    return drawn;
}
