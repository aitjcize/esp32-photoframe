#include "frame_stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "GUI_ColorMap.h"
#include "GUI_EPDGZfile.h"
#include "board_hal.h"
#include "display_manager.h"
#include "display_type.h"
#include "epaper.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "png.h"
#include "zlib.h"

static const char *TAG = "frame_stream";

// deflate's state is ~260 KB at zlib's defaults and ~38 KB at these; any gzip
// reader still inflates the result
#define SNAPSHOT_WINDOW_BITS 12
#define SNAPSHOT_MEM_LEVEL 5
#define SNAPSHOT_OUT_CHUNK 1024

typedef struct {
    uint8_t *row;
    int next_y;
    frame_rect_t overlay[FRAME_STREAM_MAX_RECTS];
    int overlay_count;

    const char *snap_path;  // NULL when no snapshot was asked for
    FILE *snap_fp;
    z_stream snap;
    uint8_t *snap_out;
    bool snap_ready;  // deflater initialized
    bool snap_failed;
} frame_stream_t;

static frame_stream_t fs;

size_t frame_stream_row_bytes(void)
{
    return ((size_t) BOARD_HAL_DISPLAY_WIDTH + 1) / 2;
}

static void snapshot_drain(int flush)
{
    do {
        fs.snap.next_out = fs.snap_out;
        fs.snap.avail_out = SNAPSHOT_OUT_CHUNK;
        if (deflate(&fs.snap, flush) == Z_STREAM_ERROR) {
            fs.snap_failed = true;
            return;
        }
        size_t have = SNAPSHOT_OUT_CHUNK - fs.snap.avail_out;
        if (have > 0 && fwrite(fs.snap_out, 1, have, fs.snap_fp) != have) {
            ESP_LOGE(TAG, "Failed to write frame snapshot");
            fs.snap_failed = true;
            return;
        }
    } while (fs.snap.avail_out == 0);
}

static void snapshot_open(const char *path)
{
    fs.snap_path = path;
    fs.snap_fp = fopen(path, "wb");
    fs.snap_out = malloc(SNAPSHOT_OUT_CHUNK);
    // windowBits + 16 selects the gzip wrapper GUI_ReadEPDGZ expects
    fs.snap_ready =
        fs.snap_fp && fs.snap_out &&
        deflateInit2(&fs.snap, Z_DEFAULT_COMPRESSION, Z_DEFLATED, SNAPSHOT_WINDOW_BITS + 16,
                     SNAPSHOT_MEM_LEVEL, Z_DEFAULT_STRATEGY) == Z_OK;
    if (!fs.snap_ready) {
        ESP_LOGE(TAG, "Failed to start frame snapshot %s", path);
        fs.snap_failed = true;
    }
}

static void snapshot_write_row(void)
{
    if (!fs.snap_ready || fs.snap_failed) {
        return;
    }
    fs.snap.next_in = fs.row;
    fs.snap.avail_in = frame_stream_row_bytes();
    snapshot_drain(Z_NO_FLUSH);
}

// Keep the snapshot only if every row made it into the file
static esp_err_t snapshot_close(bool keep)
{
    if (fs.snap_ready) {
        if (keep && !fs.snap_failed) {
            fs.snap.next_in = NULL;
            fs.snap.avail_in = 0;
            snapshot_drain(Z_FINISH);
        }
        deflateEnd(&fs.snap);
    }
    free(fs.snap_out);
    // Buffered writes can surface a full-disk error only at close
    if (fs.snap_fp && fclose(fs.snap_fp) != 0) {
        fs.snap_failed = true;
    }
    if (!keep || fs.snap_failed) {
        unlink(fs.snap_path);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Saved frame snapshot: %s", fs.snap_path);
    return ESP_OK;
}

void frame_stream_set_pixel(uint8_t *row, int x, uint8_t color)
{
    if (x < 0 || x >= BOARD_HAL_DISPLAY_WIDTH) {
        return;
    }
    uint8_t *p = &row[x / 2];
    if (x % 2 == 0) {
        *p = (uint8_t) ((*p & 0x0F) | (color << 4));
    } else {
        *p = (uint8_t) ((*p & 0xF0) | (color & 0x0F));
    }
}

static void clear_row(void)
{
    uint8_t white = display_type_is_gray(BOARD_HAL_DISPLAY_TYPE) ? 0xF : EPD_7IN3E_WHITE;
    memset(fs.row, white * 0x11, frame_stream_row_bytes());
}

esp_err_t frame_stream_begin(const char *snapshot_path, bool flip_180, const frame_rect_t *overlay,
                             int overlay_count)
{
    fs = (frame_stream_t){0};
    fs.row = malloc(frame_stream_row_bytes());
    if (!fs.row) {
        ESP_LOGE(TAG, "Failed to allocate row buffer");
        return ESP_ERR_NO_MEM;
    }
    clear_row();
    if (overlay && overlay_count > 0 && overlay_count <= FRAME_STREAM_MAX_RECTS) {
        memcpy(fs.overlay, overlay, overlay_count * sizeof(*overlay));
        fs.overlay_count = overlay_count;
    }

    if (!epaper_stream_begin(flip_180)) {
        ESP_LOGE(TAG, "The panel doesn't take a frame");
        epaper_stream_end(false);
        free(fs.row);
        fs.row = NULL;
        return DISPLAY_ERR_PANEL;
    }
    if (snapshot_path) {
        snapshot_open(snapshot_path);
    }
    return ESP_OK;
}

uint8_t *frame_stream_row(void)
{
    return fs.row;
}

int frame_stream_rows_sent(void)
{
    return fs.next_y;
}

void frame_stream_send_row(void)
{
    const int y = fs.next_y;
    if (y >= BOARD_HAL_DISPLAY_HEIGHT) {
        return;
    }
    if (fs.snap_path) {
        snapshot_write_row();
    }
    for (int i = 0; i < fs.overlay_count; i++) {
        const frame_rect_t *r = &fs.overlay[i];
        for (int x = r->x0; y >= r->y0 && y <= r->y1 && x <= r->x1; x++) {
            frame_stream_set_pixel(fs.row, x, r->color);
        }
    }
    epaper_stream_write(fs.row, frame_stream_row_bytes());
    clear_row();

    // Let the IDLE task feed the watchdog
    if ((++fs.next_y & 63) == 0) {
        vTaskDelay(1);
    }
}

void frame_stream_send_rgb_row(const uint8_t *rgb, int width)
{
    GUI_RGBMapFn map_rgb =
        display_type_is_gray(BOARD_HAL_DISPLAY_TYPE) ? GUI_RGBToGray16 : GUI_RGBToSpectra6;
    for (int x = 0; x < width && x < BOARD_HAL_DISPLAY_WIDTH; x++) {
        const uint8_t *p = &rgb[x * 3];
        frame_stream_set_pixel(fs.row, x, map_rgb(p[0], p[1], p[2]));
    }
    frame_stream_send_row();
}

static int send_epdgz_row(void *ctx, int y, const uint8_t *row)
{
    (void) ctx;
    (void) y;
    memcpy(fs.row, row, frame_stream_row_bytes());
    frame_stream_send_row();
    return 0;
}

static esp_err_t send_png(FILE *fp)
{
    uint8_t sig[8];
    if (fread(sig, 1, 8, fp) != 8 || png_sig_cmp(sig, 0, 8) != 0) {
        ESP_LOGE(TAG, "Not a valid PNG file");
        return ESP_FAIL;
    }

    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info_ptr = png_ptr ? png_create_info_struct(png_ptr) : NULL;
    // Both change between setjmp and a longjmp back to it
    png_bytep volatile row = NULL;
    volatile esp_err_t result = ESP_FAIL;
    if (!png_ptr || !info_ptr) {
        goto done;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        ESP_LOGE(TAG, "PNG decode error");
        goto done;
    }

    png_init_io(png_ptr, fp);
    png_set_sig_bytes(png_ptr, 8);
    png_read_info(png_ptr, info_ptr);
    if (png_get_interlace_type(png_ptr, info_ptr) != PNG_INTERLACE_NONE) {
        ESP_LOGE(TAG, "Interlaced PNG cannot be streamed");
        goto done;
    }

    // Any PNG flavor to 8-bit RGB
    png_set_expand(png_ptr);
    png_set_strip_16(png_ptr);
    png_set_strip_alpha(png_ptr);
    png_set_packing(png_ptr);
    png_set_gray_to_rgb(png_ptr);
    png_read_update_info(png_ptr, info_ptr);
    if (png_get_channels(png_ptr, info_ptr) != 3) {
        ESP_LOGE(TAG, "Unexpected PNG channel count");
        goto done;
    }
    row = malloc(png_get_rowbytes(png_ptr, info_ptr));
    if (!row) {
        ESP_LOGE(TAG, "Failed to allocate PNG row buffer");
        goto done;
    }

    int width = (int) png_get_image_width(png_ptr, info_ptr);
    int height = (int) png_get_image_height(png_ptr, info_ptr);
    for (int y = 0; y < height && y < BOARD_HAL_DISPLAY_HEIGHT; y++) {
        png_read_row(png_ptr, row, NULL);
        frame_stream_send_rgb_row(row, width);
    }
    result = ESP_OK;

done:
    free(row);
    if (png_ptr) {
        png_destroy_read_struct(&png_ptr, info_ptr ? &info_ptr : NULL, NULL);
    }
    return result;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) |
           ((uint32_t) p[3] << 24);
}

// Keep the row size and file offsets within a 32-bit size_t and long
#define BMP_MAX_DIM 16384
#define BMP_MAX_HEADER 0x100000

// Rows are fetched by seeking: BMPs usually store them bottom to top
static esp_err_t send_bmp(FILE *fp)
{
    uint8_t hdr[54];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr) || hdr[0] != 'B' || hdr[1] != 'M') {
        ESP_LOGE(TAG, "Not a valid BMP file");
        return ESP_FAIL;
    }
    uint32_t offset = le32(&hdr[10]);
    int32_t width = (int32_t) le32(&hdr[18]);
    int32_t height = (int32_t) le32(&hdr[22]);
    uint16_t bpp = (uint16_t) (hdr[28] | (hdr[29] << 8));
    bool top_down = height < 0;
    if (bpp != 24 || width <= 0 || width > BMP_MAX_DIM || height == 0 || height > BMP_MAX_DIM ||
        height < -BMP_MAX_DIM || offset > BMP_MAX_HEADER) {
        ESP_LOGE(TAG, "Unsupported BMP (%ldx%ld, %u bpp)", (long) width, (long) height, bpp);
        return ESP_FAIL;
    }
    if (top_down) {
        height = -height;
    }

    size_t row_padded = ((size_t) width * 3 + 3) & ~(size_t) 3;
    uint8_t *row = malloc(row_padded);
    if (!row) {
        ESP_LOGE(TAG, "Failed to allocate BMP row buffer");
        return ESP_ERR_NO_MEM;
    }
    esp_err_t result = ESP_OK;
    for (int y = 0; y < height && y < BOARD_HAL_DISPLAY_HEIGHT; y++) {
        long file_row = top_down ? y : (height - 1 - y);
        if (fseek(fp, (long) offset + file_row * (long) row_padded, SEEK_SET) != 0 ||
            fread(row, 1, row_padded, fp) != row_padded) {
            ESP_LOGE(TAG, "BMP read failed at row %d", y);
            result = ESP_FAIL;
            break;
        }
        for (int32_t x = 0; x < width && x < BOARD_HAL_DISPLAY_WIDTH; x++) {
            uint8_t blue = row[x * 3];
            row[x * 3] = row[x * 3 + 2];
            row[x * 3 + 2] = blue;
        }
        frame_stream_send_rgb_row(row, width);
    }
    free(row);
    return result;
}

esp_err_t frame_stream_send_file(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (ext && strcasecmp(ext, ".epdgz") == 0) {
        return GUI_ReadEPDGZRows(path, frame_stream_row_bytes(), BOARD_HAL_DISPLAY_HEIGHT,
                                 send_epdgz_row, NULL) == 0
                   ? ESP_OK
                   : ESP_FAIL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Cannot open %s", path);
        return ESP_FAIL;
    }
    esp_err_t err = ext && strcasecmp(ext, ".png") == 0 ? send_png(fp) : send_bmp(fp);
    fclose(fp);
    return err;
}

esp_err_t frame_stream_end(bool refresh, esp_err_t *snapshot_err)
{
    while (refresh && fs.next_y < BOARD_HAL_DISPLAY_HEIGHT) {
        clear_row();
        frame_stream_send_row();
    }

    esp_err_t snap = fs.snap_path ? snapshot_close(refresh) : ESP_OK;
    if (snapshot_err) {
        *snapshot_err = snap;
    }

    if (refresh) {
        ESP_LOGI(TAG, "Starting e-paper display update (this takes ~30 seconds)");
    }
    bool ok = epaper_stream_end(refresh);
    free(fs.row);
    fs.row = NULL;
    if (refresh && !ok) {
        ESP_LOGE(TAG, "Panel refresh failed");
        return DISPLAY_ERR_PANEL;
    }
    return ESP_OK;
}
