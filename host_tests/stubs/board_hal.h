// Host-test stub for board_hal.h — panel dimensions are test-controllable
// globals so rotation/scaling behavior can be exercised for any panel shape.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern int test_board_display_width;
extern int test_board_display_height;
extern const char *test_board_display_type;  // "spectra6", "gc16", "gc4" or "bw"

#define BOARD_HAL_DISPLAY_WIDTH test_board_display_width
#define BOARD_HAL_DISPLAY_HEIGHT test_board_display_height
#define BOARD_HAL_DISPLAY_TYPE test_board_display_type

#ifdef TEST_STICKY
#include "../../components/board_hal/include/board_seeedstudio_reterminal_sticky.h"
#elif defined(TEST_BLOOMIN8)
#define GPIO_NUM_3 3
#define GPIO_NUM_8 8
#include "../../components/board_hal/include/board_bloomin8_133_gen1.h"
void board_hal_set_bt_power(bool enabled);
#elif defined(TEST_BLOOMIN8_GEN2)
#include "../../components/board_hal/include/board_bloomin8_133_gen2.h"
#else
// A board mounted upside down, so the "keeps the board default" paths are
// told apart from a stored 0
#define BOARD_HAL_DISPLAY_ROTATION_DEG 180
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_LANDSCAPE
#define BOARD_HAL_NAME "host_board"
#endif

#ifdef TEST_BT_WAKE_BOARD
#define BOARD_HAL_WAKEUP_KEY 5
#define BOARD_HAL_BT_WAKE_PINS BOARD_HAL_WAKEUP_KEY, 14, 15, 16, 17, 18
#endif

// The board's panels (epaper_panel.h); defined by the tests that need it
typedef struct epaper_panel epaper_panel_t;
const epaper_panel_t *const *board_hal_get_panels(size_t *count);

// The battery; defined by the tests that need it
bool board_hal_is_battery_connected(void);
bool board_hal_is_usb_connected(void);
bool board_hal_is_charging(void);
int board_hal_get_battery_percent(void);

#ifdef __cplusplus
}
#endif
