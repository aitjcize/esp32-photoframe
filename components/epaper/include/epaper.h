#ifndef EPAPER_H
#define EPAPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epaper_panel.h"

// Resolution APIs
uint16_t epaper_get_width(void);
uint16_t epaper_get_height(void);

// *******************************
// Color Index
// ********************************
#define EPD_7IN3E_BLACK 0x0   /// 000
#define EPD_7IN3E_WHITE 0x1   /// 001
#define EPD_7IN3E_YELLOW 0x2  /// 010
#define EPD_7IN3E_RED 0x3     /// 011
#define EPD_7IN3E_BLUE 0x5    /// 101
#define EPD_7IN3E_GREEN 0x6   /// 110

#ifdef __cplusplus
extern "C" {
#endif

// How the board wires its panel connector
struct epaper_config {
    int spi_host;
    int pin_cs;
    int pin_dc;
    int pin_rst;  // -1 if the controller has no reset line
    int pin_busy;
    int pin_cs1;     // For 13.3" Dual CS
    int pin_enable;  // Optional power enable
    // The board cuts the panel's power itself after deep sleep (a PMIC rail,
    // or a switch on the reset line), so the driver parks the panel lines as it
    // does for pin_enable.
    bool rail_cut_by_board;
    // EL133UF1 on the Gen 1 Canvas uses command-first SPI with D/C held low.
    bool nca_bloomin8;
    // HT133A01 on the Gen 2 Canvas: the same framing without a D/C pin
    // (pin_dc -1), and the select lines stay low while the panel is busy.
    bool nca_bloomin8_gen2;
    // Waveshare's register values for its 13.3" boards instead of Seeed's
    bool nca_waveshare;

    // --- IT8951-only panel options; ignored by the other drivers ---
    // Panel geometry to fall back on if GetSystemInfo can't be read (0 = use the
    // driver's built-in default).
    int panel_w;
    int panel_h;
    // VCOM magnitude in mV to program explicitly, e.g. 2300 for -2.30 V (0 =
    // keep whatever is stored in the controller's waveform flash).
    int vcom_mv;

    // --- ED2208-GCA-only options; 0/false keep the driver's own ---
    // Good Display's GDEP073E01 register set (GxEPD2 and the paperlesspaper
    // firmware use it) instead of the Waveshare/Seeed one.
    bool gca_gdep073e01_init;
    // SPI clock of the panel
    int gca_spi_hz;
};

// Pick the panel epaper_init() brings up, from the board's list
//
// Called once at boot, before board_hal_init().
void epaper_select(const epaper_panel_t *panel);

// The selected panel, or NULL before epaper_select()
const epaper_panel_t *epaper_get_panel(void);

// The selected panel's color model ("spectra6", "gc16", "gc4", "bw", "bwry")
const char *epaper_get_display_type(void);

// Initialize the selected panel's controller
// @param cfg How the board wires the panel connector
void epaper_init(const epaper_config_t *cfg);

// Send image buffer to display
// @param image Pointer to image buffer
// @return false if the panel's driver reported a failed refresh
bool epaper_display(uint8_t *image);

// Clear display with specific color
// @param image Buffer to use for clearing (size must match display)
// @param color Color to clear with
void epaper_clear(uint8_t *image, uint8_t color);

// Set the panel temperature in degrees Celsius.
//
// Controllers that select their display waveform by temperature (e.g. IT8951)
// use this to pick the right waveform; feeding a live reading improves grayscale
// quality and reduces ghosting. Only implemented by drivers that need it.
//
// @param celsius Panel temperature in degrees Celsius
void epaper_set_temperature(int8_t celsius);

// Send a frame in pieces, for boards without the RAM to hold one: it goes
// straight into the controller's own frame memory. After begin, end must be
// called on every path. Only drivers used on such boards have these.
//
// @param flip_180 Scan the frame rotated by 180 degrees, so one sent top row
//                 first can be shown upside down
// @return false if the panel doesn't answer
bool epaper_stream_begin(bool flip_180);

// Send the next whole rows, packed as epaper_display takes them
void epaper_stream_write(const uint8_t *data, size_t len);

// @param refresh Show the frame; false abandons it, and the panel keeps its
//                picture
// @return false if the panel failed to load or refresh the frame
bool epaper_stream_end(bool refresh);

// Enter deep sleep mode
void epaper_enter_deepsleep(void);

// What a driver does to the panel lines on the way into deep sleep: park them
// (grounded, pull-ups off, latched) when the panel loses power, and cut the
// enable pin only when there is one.
typedef struct {
    bool park_lines;
    bool cut_enable;
} epaper_sleep_plan_t;

epaper_sleep_plan_t epaper_sleep_plan(const epaper_config_t *cfg);

// Get display width
// @return width in pixels
uint16_t epaper_get_width(void);

// Get display height
// @return height in pixels
uint16_t epaper_get_height(void);

#ifdef __cplusplus
}
#endif

#endif  // !EPAPER_H
