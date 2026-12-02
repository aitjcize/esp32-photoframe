// Host-test stub for board_hal.h — panel dimensions are test-controllable
// globals so rotation/scaling behavior can be exercised for any panel shape.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern int test_board_display_width;
extern int test_board_display_height;
extern const char *test_board_display_type;  // "spectra6", "gc16" or "gc4"

#define BOARD_HAL_DISPLAY_WIDTH test_board_display_width
#define BOARD_HAL_DISPLAY_HEIGHT test_board_display_height
#define BOARD_HAL_DISPLAY_TYPE test_board_display_type

// A board mounted upside down, so the "keeps the board default" paths are
// told apart from a stored 0
#define BOARD_HAL_DISPLAY_ROTATION_DEG 180
#define BOARD_HAL_NAME "host_board"

// epaper.h, which the real board_hal.h includes
void epaper_set_mirror(bool mirror);

#ifdef __cplusplus
}
#endif
