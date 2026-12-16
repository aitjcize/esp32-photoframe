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
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "image_pick.h"
#include "image_routes.h"
#include "nvs.h"
#include "processing_settings.h"
#include "storage.h"
#include "utils.h"
#include "zlib.h"

static const char *TAG = "display_manager";
#define NVS_LAST_IMAGE_KEY "last_image"

// Streamed processing plus a panel refresh can hold the mutex for a minute or
// more; waiters queue for it instead of failing spuriously.
#define DISPLAY_LOCK_TIMEOUT_MS (120 * 1000)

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

static uint8_t *epd_image_buffer = NULL;
static uint32_t image_buffer_size;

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

    image_buffer_size = ((BOARD_HAL_DISPLAY_WIDTH % 2 == 0) ? (BOARD_HAL_DISPLAY_WIDTH / 2)
                                                            : (BOARD_HAL_DISPLAY_WIDTH / 2 + 1)) *
                        BOARD_HAL_DISPLAY_HEIGHT;
    epd_image_buffer = (uint8_t *) heap_caps_malloc(image_buffer_size, MALLOC_CAP_SPIRAM);
    if (!epd_image_buffer) {
        ESP_LOGE(TAG, "Failed to allocate image buffer");
        return ESP_FAIL;
    }

    display_manager_initialize_paint();

    ESP_LOGI(TAG, "Display manager initialized");
    return ESP_OK;
}

void display_manager_initialize_paint(void)
{
    Paint_NewImage(epd_image_buffer, BOARD_HAL_DISPLAY_WIDTH, BOARD_HAL_DISPLAY_HEIGHT,
                   config_manager_get_display_rotation_deg() % 360, display_white_color());
    Paint_SetScale(display_is_grayscale() ? 16 : 6);
    Paint_SelectImage(epd_image_buffer);
}

// Fill a rectangle given in viewer space, both corners inclusive. Rotated,
// viewer (x, y) maps to native (Paint.Width - 1 - y, x), as in image_processor.
static void badge_fill(bool rotated, int x0, int y0, int x1, int y1, UWORD color)
{
    if (rotated) {
        Paint_DrawRectangle(Paint.Width - 1 - y1, x0, Paint.Width - 1 - y0, x1, color,
                            DOT_PIXEL_1X1, DRAW_FILL_FULL);
    } else {
        Paint_DrawRectangle(x0, y0, x1, y1, color, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    }
}

// Draws a depleted battery icon in the top-right corner. Called after any album
// snapshot is saved, so a saved frame never carries it.
static void draw_low_battery_badge(void)
{
#ifdef LOW_BATTERY_BADGE_DEMO_PERCENT
    // Build with EXTRA_CPPFLAGS=-DLOW_BATTERY_BADGE_DEMO_PERCENT=12 to see it on USB.
    int percent = LOW_BATTERY_BADGE_DEMO_PERCENT;
#else
    if (!config_manager_get_low_battery_indicator()) {
        return;
    }
    if (!board_hal_is_battery_connected() || board_hal_is_usb_connected() ||
        board_hal_is_charging()) {
        return;
    }
    int percent = board_hal_get_battery_percent();
    if (percent < 0 || percent > 100 || percent > config_manager_get_low_battery_threshold()) {
        return;
    }
#endif
    ESP_LOGI(TAG, "Battery at %d%%, drawing low battery badge", percent);

    // Lay out in the viewer's space; the picture is rotated into the buffer when
    // the orientation differs from the panel's native layout.
    const bool rotated =
        (Paint.Width > Paint.Height) !=
        (config_manager_get_display_orientation() == DISPLAY_ORIENTATION_LANDSCAPE);
    const int view_w = rotated ? Paint.Height : Paint.Width;
    const int view_h = rotated ? Paint.Width : Paint.Height;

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
        return;
    }
    const int x0 = view_w - margin - box_w;
    const int y0 = margin;

    // White card behind the icon so it reads on any picture
    badge_fill(rotated, x0, y0, x0 + box_w - 1, y0 + box_h - 1, white);

    // Depleted battery: outline, terminal nub and a thin sliver of charge
    const int ix = x0 + pad;
    const int iy = y0 + pad;
    const int ix1 = ix + icon_w - 1;
    const int iy1 = iy + icon_h - 1;
    badge_fill(rotated, ix, iy, ix1, iy + stroke - 1, black);
    badge_fill(rotated, ix, iy1 - stroke + 1, ix1, iy1, black);
    badge_fill(rotated, ix, iy, ix + stroke - 1, iy1, black);
    badge_fill(rotated, ix1 - stroke + 1, iy, ix1, iy1, black);
    badge_fill(rotated, ix1 + 1, iy + (icon_h - nub_h) / 2, ix1 + nub_w,
               iy + (icon_h + nub_h) / 2 - 1, black);
    const int inset = 5 * u;
    badge_fill(rotated, ix + inset, iy + inset, ix + inset + 6 * u - 1, iy1 - inset, alert);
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
    ESP_LOGI(TAG, "Free heap before display: %lu bytes", esp_get_free_heap_size());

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
    ESP_LOGI(TAG, "Free heap before epaper_display: %lu bytes", esp_get_free_heap_size());

    draw_low_battery_badge();

    ESP_LOGI(TAG, "Calling epaper_display...");
    if (!display_panel()) {
        xSemaphoreGive(display_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "epaper_display returned successfully");

    ESP_LOGI(TAG, "E-paper display update complete");
    ESP_LOGI(TAG, "Free heap after display: %lu bytes", esp_get_free_heap_size());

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
    ESP_LOGI(TAG, "Free heap before display: %lu bytes", esp_get_free_heap_size());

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
    ESP_LOGI(TAG, "Free heap before epaper_display: %lu bytes", esp_get_free_heap_size());

    draw_low_battery_badge();

    ESP_LOGI(TAG, "Calling epaper_display...");
    if (!display_panel()) {
        xSemaphoreGive(display_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "epaper_display returned successfully");

    ESP_LOGI(TAG, "E-paper display update complete");
    ESP_LOGI(TAG, "Free heap after display: %lu bytes", esp_get_free_heap_size());

    current_image[0] = '\0';

    xSemaphoreGive(display_mutex);

    ESP_LOGI(TAG, "RGB buffer displayed successfully");
    return ESP_OK;
}

esp_err_t display_manager_begin_rgb_stream(void)
{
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
            return ESP_ERR_INVALID_STATE;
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
        return ESP_ERR_INVALID_STATE;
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
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Calibration pattern displayed successfully");
    return ESP_OK;
}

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

static void rotate_sequential(char **enabled_albums, int album_count)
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
                        if (shown == ESP_ERR_TIMEOUT || shown == ESP_ERR_INVALID_STATE) {
                            // Another file won't fix a busy or failed panel.
                            ESP_LOGE(TAG, "Display unavailable; giving up this rotation");
                            closedir(dir);
                            return;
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
                        return;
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
            } else {
                ESP_LOGE(TAG, "Failed to display %s on wrap-around; giving up for this rotation",
                         first_image);
            }
        } else {
            ESP_LOGW(TAG, "No images found in any enabled albums.");
        }
    }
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

static void rotate_random(char **enabled_albums, int album_count)
{
    ESP_LOGI(TAG, "Random rotation mode");

    if (last_displayed_image[0] == '\0') {
        load_last_displayed_image();
    }

    // Picked during the album walk so memory doesn't grow with the album (#165).
    // On the heap, since this runs on the 6 KB main task too.
    struct {
        image_pick_t pick;
        char failed[IMAGE_PICK_PATH_MAX];
    } *state = malloc(sizeof(*state));
    if (!state) {
        ESP_LOGE(TAG, "Failed to allocate random rotation state");
        return;
    }

    // Avoid repeating the image on the panel unless it is the only one
    image_pick_init(&state->pick, last_displayed_image, NULL);
    offer_album_images(enabled_albums, album_count, &state->pick);
    const char *chosen = image_pick_finish(&state->pick);
    if (!chosen) {
        ESP_LOGW(TAG, "No images found in enabled albums");
        free(state);
        return;
    }

    ESP_LOGI(TAG, "Auto-rotate: Displaying random image, picked from %lu: %s",
             (unsigned long) state->pick.candidates, chosen);
    esp_err_t shown = display_manager_show_image(chosen);
    if (shown == ESP_OK) {
        save_last_displayed_image(chosen);
    } else if (shown == ESP_ERR_TIMEOUT || shown == ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Display unavailable; giving up this rotation");
    } else {
        ESP_LOGW(TAG, "Failed to display %s, trying a different image instead", chosen);
        // Recover from a transient read glitch with exactly one other image.
        strncpy(state->failed, chosen, sizeof(state->failed) - 1);
        state->failed[sizeof(state->failed) - 1] = '\0';
        image_pick_init(&state->pick, last_displayed_image, state->failed);
        offer_album_images(enabled_albums, album_count, &state->pick);
        const char *retry = image_pick_finish(&state->pick);
        if (!retry || display_manager_show_image(retry) != ESP_OK) {
            ESP_LOGE(TAG,
                     "Auto-rotate: replacement image also failed to display; giving up "
                     "for this rotation");
        } else {
            ESP_LOGI(TAG, "Auto-rotate: recovered by displaying %s instead", retry);
            save_last_displayed_image(retry);
        }
    }

    free(state);
}

void display_manager_rotate_from_storage(void)
{
    if (!config_manager_get_auto_rotate()) {
        ESP_LOGI(TAG, "Manual rotation triggered (auto-rotate is disabled)");
    } else {
        ESP_LOGI(TAG, "Rotating from storage");
    }

    if (!storage_has_persistent_storage()) {
        ESP_LOGI(TAG, "Storage not mounted - skipping rotation");
        return;
    }

    char **enabled_albums = NULL;
    int album_count = 0;
    if (album_manager_get_enabled_albums(&enabled_albums, &album_count) != ESP_OK ||
        album_count == 0) {
        ESP_LOGW(TAG, "No enabled albums for auto-rotate");
        return;
    }

    ESP_LOGD(TAG, "Collecting images from %d enabled album(s)", album_count);
    for (int i = 0; i < album_count; i++) {
        ESP_LOGD(TAG, "  Enabled album[%d]: %s", i, enabled_albums[i]);
    }

    // Disable albums removed from the SD card
    bool found_stale_albums = false;
    for (int i = 0; i < album_count; i++) {
        if (!album_manager_album_exists(enabled_albums[i])) {
            ESP_LOGW(TAG, "Album '%s' no longer exists on SD card, disabling it",
                     enabled_albums[i]);
            album_manager_set_album_enabled(enabled_albums[i], false);
            found_stale_albums = true;
        }
    }

    if (found_stale_albums) {
        album_manager_free_album_list(enabled_albums, album_count);
        if (album_manager_get_enabled_albums(&enabled_albums, &album_count) != ESP_OK ||
            album_count == 0) {
            ESP_LOGW(TAG, "No enabled albums remaining after cleanup");
            return;
        }
        ESP_LOGI(TAG, "After cleanup: %d enabled album(s)", album_count);
    }

    sd_rotation_mode_t mode = config_manager_get_sd_rotation_mode();

    if (mode == SD_ROTATION_SEQUENTIAL) {
        rotate_sequential(enabled_albums, album_count);
    } else {
        rotate_random(enabled_albums, album_count);
    }

    album_manager_free_album_list(enabled_albums, album_count);
    ESP_LOGI(TAG, "Rotation complete");
}
