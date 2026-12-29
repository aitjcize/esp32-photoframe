#ifndef IMAGE_PROCESSOR_H
#define IMAGE_PROCESSOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display_manager.h"
#include "esp_err.h"

typedef enum {
    DITHER_FLOYD_STEINBERG,
    DITHER_STUCKI,
    DITHER_BURKES,
    DITHER_SIERRA
} dither_algorithm_t;

typedef enum {
    IMAGE_FORMAT_UNKNOWN,
    IMAGE_FORMAT_PNG,
    IMAGE_FORMAT_BMP,
    IMAGE_FORMAT_JPG,
    IMAGE_FORMAT_EPD_GZ
} image_format_t;

esp_err_t image_processor_init(void);

// Process image from file to file (legacy interface)
//
// This function reads from input_path, processes the image, and writes to output_path.
// For SD-card systems, this is the preferred interface.
esp_err_t image_processor_process(const char *input_path, const char *output_path,
                                  dither_algorithm_t dither_algorithm);

// Process image from memory buffer and show it on the display
//
// This function takes raw image data (PNG or JPG), processes it, and streams
// the result row by row straight into the display buffer, then refreshes the
// panel. The full-resolution processed image is never materialized in RAM.
//
// @param input_data Raw image data (PNG or JPG format)
// @param input_size Size of input data in bytes
// @param format Image format of input data
// @param dither_algorithm Dithering algorithm to use
// @param pub What to publish on completion (current-image name, optional
//            album snapshot and fallback; see display_publish_t); NULL for
//            an anonymous buffer display
// @return esp_err_t ESP_OK on success; ESP_ERR_NOT_FINISHED when displayed
//         but the requested snapshot failed
esp_err_t image_processor_process_to_display(const uint8_t *input_data, size_t input_size,
                                             image_format_t format,
                                             dither_algorithm_t dither_algorithm,
                                             const display_publish_t *pub);

// Display a PNG file, processing it only when necessary
//
// A pre-processed PNG (native dimensions, every pixel a theoretical output
// color) is validated and painted straight from the file in a single decode
// with no RAM copy; anything else falls back to
// image_processor_process_to_display. Preferred entry point for PNG display
// requests. With release_source set, the file is unlinked as soon as an
// in-RAM copy exists (for MemFS-backed sources that live in PSRAM).
esp_err_t image_processor_process_or_display_png(const char *path,
                                                 dither_algorithm_t dither_algorithm,
                                                 const display_publish_t *pub, bool release_source);

esp_err_t image_processor_reload_palette(void);

// Whether the frame has the memory (PSRAM) to convert a picture for its panel.
// Without it only pictures already prepared for the panel are shown; others
// fail with ESP_ERR_NOT_SUPPORTED.
bool image_processor_can_convert(void);

// Human-readable reason for the most recent processing failure
//
// Empty string when the last operation succeeded. Suitable for appending to
// HTTP error responses.
const char *image_processor_get_last_error(void);

image_format_t image_processor_detect_format(const char *input_path);

// Detect image format from buffer data
image_format_t image_processor_detect_format_buffer(const uint8_t *data, size_t size);

#endif
