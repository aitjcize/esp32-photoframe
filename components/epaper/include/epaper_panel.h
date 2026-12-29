#pragma once

// A panel a board can drive, and the controller driver that drives it. Each
// driver component describes the panels it knows; a board lists the panels
// its connector takes (board_hal_get_panels), and the one in use is picked at
// boot (epaper_select) before board_hal_init calls epaper_init. Kept free of
// ESP-IDF headers so the choice is host-tested.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct epaper_config epaper_config_t;
typedef struct epaper_panel epaper_panel_t;

// What a controller driver does; epaper.h's functions call these for the
// selected panel
typedef struct {
    void (*init)(const epaper_config_t *cfg, const epaper_panel_t *panel);
    void (*display)(uint8_t *image);
    void (*clear)(uint8_t *image, uint8_t color);
    void (*enter_deepsleep)(void);
    // Mirror the picture left to right as it is sent; see epaper_panel_t.mirror
    void (*set_mirror)(bool mirror);
    // Only for controllers that pick their waveform by temperature; may be NULL
    void (*set_temperature)(int8_t celsius);
    uint16_t (*get_width)(void);
    uint16_t (*get_height)(void);
    // Whether the last display() refreshed the panel; NULL if the driver can't
    // tell (counted as success)
    bool (*last_display_succeeded)(void);
    // See epaper_stream_begin; NULL if only whole frames can be shown
    bool (*stream_begin)(bool flip_180);
    void (*stream_write)(const uint8_t *data, size_t len);
    bool (*stream_end)(bool refresh);
} epaper_driver_t;

struct epaper_panel {
    // Stored to remember the choice and reported by the API: never change one
    const char *id;
    // For people: size, colors, and what tells it apart from the board's other
    // panels (the model on the ribbon, the connector)
    const char *label;
    // The color model the server and the web UI dither for: "spectra6",
    // "gc16" (16 grays), "gc4" (4 grays), "bw" (black and white) or "bwry"
    // (black, white, red and yellow)
    const char *display_type;
    // The connector it takes on a board with more than one ("24-pin",
    // "50-pin"), or NULL
    const char *connector;
    const epaper_driver_t *driver;
    // IT8951: the panel's source lines run right to left, so a row has to
    // reach it in reverse pixel order (the ED103TC2 does; the M5Paper's
    // ED047TC2 does not). The driver picks the image-load byte order and row
    // order to match; see driver_it8951.c.
    bool scan_right_to_left;
    // The panel scans its rows the other way from the driver's other panels,
    // so every row is mirrored as it is sent (#161)
    bool mirror;
};

// The panels the drivers describe (each defined by its driver component, so
// only those of the drivers a board builds in can be used)
extern const epaper_panel_t epaper_panel_7in3_spectra6;   // ED2208-GCA
extern const epaper_panel_t epaper_panel_7in09_spectra6;  // GDEB0709E01
extern const epaper_panel_t epaper_panel_13in3_spectra6;  // ED2208-NCA
extern const epaper_panel_t epaper_panel_4in2_bwry;       // HX8717
extern const epaper_panel_t epaper_panel_3in97_gray4;     // SSD1677 / SSD2677
extern const epaper_panel_t epaper_panel_4in26_bw;        // SSD1677
extern const epaper_panel_t epaper_panel_7in5_gray4;      // UC8179
extern const epaper_panel_t epaper_panel_7in5_bw;         // UC8179
extern const epaper_panel_t epaper_panel_10in3_ed103tc2;  // IT8951
extern const epaper_panel_t epaper_panel_10in3_es103tc1;  // IT8951
extern const epaper_panel_t epaper_panel_4in7_ed047tc2;   // IT8951

// The panel to drive, from the board's list (n >= 1; the first is the board's
// default): the stored choice if the list has it, otherwise the default.
const epaper_panel_t *epaper_panel_choose(const epaper_panel_t *const *panels, size_t n,
                                          const char *stored_id);

// Whether the board's panels include both a color and a grayscale one, so a
// picture stored for one may be shown on the other (the XIAO EE04)
bool epaper_panels_mix_color_models(const epaper_panel_t *const *panels, size_t n);

// The board's panel with this id, or NULL
const epaper_panel_t *epaper_panel_find(const epaper_panel_t *const *panels, size_t n,
                                        const char *id);

#ifdef __cplusplus
}
#endif
