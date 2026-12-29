#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The panel color models (epaper_panel_t.display_type): "spectra6" (6 inks),
// "bwry" (black, white, red and yellow of those), "gc16", "gc4" and "bw" (16, 4
// and 2 gray levels). Free of ESP-IDF headers so they are host-tested.

// How many gray levels a grayscale panel shows, or 0 for a color one
int display_type_gray_levels(const char *type);

// Whether the panel shows grays rather than inks: its frame buffer holds
// intensities (0 = black .. 15 = white), not ink indices
bool display_type_is_gray(const char *type);

// Whether a color panel has blue and green ink ("spectra6") or not ("bwry")
bool display_type_has_blue_green(const char *type);

// The spacing between the frame-buffer levels a grayscale panel shows: 1 on
// "gc16", 5 on "gc4" (0, 5, 10, 15), 15 on "bw" (0, 15); 1 for a color panel
int display_type_gray_step(const char *type);

// The gray (0 = black .. 15 = white) a Spectra 6 ink index looks closest to,
// by luminance: black 0, white 15, yellow 14, green 11, red 3, blue 1. An
// unknown index is white.
uint8_t display_type_ink_to_gray(uint8_t ink);

// Turn a packed 4-bit frame buffer of ink indices into grays, in place: a
// picture made for a color panel shown on a grayscale one
void display_type_inks_to_grays(uint8_t *buf, size_t len);

// Only for a board whose panels mix color and gray models
// (epaper_panels_mix_color_models): a dark 16-level picture would pass for one
// in inks.
//
// A stored picture dithered for the board's other panel -- an EE04 switched
// between its 7.3" color panel and a 7.5" one in 4 grays or black and white --
// turned into the current panel's, in place; true if it was. Told apart by
// the values it holds: ink pictures only 0..6, 4-gray and black and white ones
// only 0, 5, 10 and 15. A 16-gray panel is never switched with a color one and
// its pictures use every value, so they are left alone.
bool display_type_adapt_stored(uint8_t *buf, size_t len, const char *type);
