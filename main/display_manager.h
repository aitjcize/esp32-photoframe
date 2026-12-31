#ifndef DISPLAY_MANAGER_H
#define DISPLAY_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// The panel driver reported a failed refresh: another image won't fare better
#define DISPLAY_ERR_PANEL ESP_ERR_INVALID_STATE

esp_err_t display_manager_init(void);
// ESP_ERR_TIMEOUT if the panel stays busy, DISPLAY_ERR_PANEL if it failed
esp_err_t display_manager_show_image(const char *filename);

esp_err_t display_manager_show_calibration(void);
esp_err_t display_manager_clear(void);
bool display_manager_is_busy(void);
// Hold the panel for a draw that doesn't go through display_manager (the
// splash screens), so it can't overlap a rotation. Lock fails with
// ESP_ERR_TIMEOUT if the panel stays busy.
esp_err_t display_manager_lock(void);
void display_manager_unlock(void);
// Lock without waiting: ESP_ERR_TIMEOUT while the panel is busy
esp_err_t display_manager_try_lock(void);
// `sequential`: the schedule's storage order. Whether a picture was drawn
bool display_manager_rotate_from_storage(bool sequential);
const char *display_manager_get_current_image(void);
// An album image moved: the current-image and last-rotated records that
// name it follow it. Call with display_manager_try_lock() held.
void display_manager_note_moved(const char *from_path, const char *to_path);
// Another screen (the hotspot's join QR) was drawn over the picture; showing
// or clearing anything through this module ends that
void display_manager_note_overdrawn(void);
bool display_manager_is_overdrawn(void);

// Show again the picture the panel last showed (CURRENT_IMAGE_LINK), e.g.
// after a screen drew over it. ESP_ERR_NOT_FOUND when there is none, or it
// isn't a stored panel image (a JPEG original).
esp_err_t display_manager_show_last(void);

void display_manager_initialize_paint(void);

// Display an RGB buffer directly on the e-paper display
//
// This function takes an already-processed RGB buffer (with colors matching
// the 6-color palette) and displays it directly. This is more efficient for
// SD-card-less systems where no file I/O is needed.
//
// @param rgb_buffer RGB888 buffer (3 bytes per pixel, already dithered to palette)
// @param width Image width
// @param height Image height
// @return esp_err_t ESP_OK on success
esp_err_t display_manager_show_rgb_buffer(const uint8_t *rgb_buffer, int width, int height);

// Fills one row of the frame before the display rotation: (width + 1) / 2
// bytes, two pixels in each, the high nibble first
typedef esp_err_t (*display_row_fill_fn)(void *ctx, int y, uint8_t *row);

// Show a built-in screen made row by row, top to bottom, turned by the display
// rotation: without the low battery badge or a current-image record. Call with
// display_manager_lock() held.
esp_err_t display_manager_show_rows(display_row_fill_fn fill, void *ctx);

// Row-streaming variant of display_manager_show_rgb_buffer
//
// begin acquires the display and clears the buffer; push paints one RGB row
// (rows must arrive top to bottom); end refreshes the panel (when show is
// true) and releases the display. After a successful begin, end MUST be
// called on every path. Used by the image processor to display panel-size
// images without materializing a full RGB frame.
//
// end publishes what the display shows (see display_publish_t) and may
// snapshot the finished frame; pass NULL for an anonymous buffer display.
typedef struct {
    // Logical name recorded as the current image so /api/current_image can
    // resolve it; the named file need not exist yet. NULL clears the record.
    const char *display_name;
    // When set, gzip the finished 4bpp frame to this path as .epdgz before
    // releasing the display (album snapshot)
    const char *save_path;
    // Recorded instead of display_name -- atomically, under the display
    // mutex -- when the snapshot fails, so the link never points at a
    // missing album entry
    const char *fallback_name;
} display_publish_t;

// `pub` as end takes it: a frame streamed to the panel is saved on the way
esp_err_t display_manager_begin_rgb_stream(const display_publish_t *pub);
esp_err_t display_manager_push_rgb_row(int y, const uint8_t *rgb_row, int width);
// Column variant for rotated streaming: paints pixels (x, 0..height-1). Used
// when rows are produced in processing-space order on a rotated orientation.
esp_err_t display_manager_push_rgb_column(int x, const uint8_t *rgb_col, int height);
// Returns ESP_ERR_NOT_FINISHED when the display succeeded but the snapshot
// failed (the fallback_name, when given, has been published in its place),
// DISPLAY_ERR_PANEL when the panel failed.
esp_err_t display_manager_end_rgb_stream(bool show, const display_publish_t *pub);

#endif
