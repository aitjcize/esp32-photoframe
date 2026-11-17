#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// A frame sent to the panel controller's own memory row by row, for boards
// without the RAM to hold one (display_manager.c on boards without PSRAM).
// Rows go top to bottom, before any display rotation, which the controller
// does. Each row is deflated into the album snapshot when one was asked for,
// then the overlay is drawn over it, so a saved picture never carries that.
// Nothing shows before the refresh at the end: a frame given up halfway leaves
// the previous picture. One frame at a time, under display_manager's lock.

// A filled rectangle, corners inclusive
typedef struct {
    int x0, y0, x1, y1;
    uint8_t color;
} frame_rect_t;

// @param snapshot_path Saves the frame there as .epdgz, or NULL
// @param overlay Copied; at most FRAME_STREAM_MAX_RECTS
// @return ESP_ERR_NO_MEM or DISPLAY_ERR_PANEL, with nothing left to end
#define FRAME_STREAM_MAX_RECTS 7
esp_err_t frame_stream_begin(const char *snapshot_path, bool flip_180, const frame_rect_t *overlay,
                             int overlay_count);

// Bytes of a packed row, two pixels in each, the high nibble first
size_t frame_stream_row_bytes(void);

// The buffer of the next row, white to begin with, and sending it
uint8_t *frame_stream_row(void);
void frame_stream_send_row(void);

// The number of rows sent
int frame_stream_rows_sent(void);

void frame_stream_set_pixel(uint8_t *row, int x, uint8_t color);

// Send an RGB row mapped to the panel's colors, clipped or padded with white
// to its width
void frame_stream_send_rgb_row(const uint8_t *rgb, int width);

// Send the rows of an .epdgz, .png or (24-bit) .bmp file, clipped to the frame
esp_err_t frame_stream_send_file(const char *path);

// End the frame: `refresh` pads the rows not sent with white and shows it.
// @param snapshot_err The outcome of the snapshot, ESP_OK if none was asked
//                     for; removed unless the frame was complete. May be NULL.
// @return DISPLAY_ERR_PANEL if the panel failed
esp_err_t frame_stream_end(bool refresh, esp_err_t *snapshot_err);

#ifdef __cplusplus
}
#endif
