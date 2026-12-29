#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Row copies for drivers sending a packed 4-bit frame buffer (2 px/byte, the
// first pixel in the high nibble) to a panel. They copy src to dst, which must
// not overlap, so a driver can transform each row as it fills its DMA buffer
// instead of rewriting the frame buffer. Kept free of ESP-IDF headers so they
// are host-tested.

// Copy n bytes in reverse pixel order: the last pixel first. Applied to the
// whole row this mirrors it left to right. Applied to the bytes [n - o - k,
// n - o) of a row it gives bytes [o, o + k) of the mirrored row, for drivers
// that send a row in pieces.
void epaper_row_reverse_pixels(uint8_t *dst, const uint8_t *src, size_t n);

// Copy n bytes (even) with the 16-bit words -- 4 pixels each -- in reverse
// order and each word's two bytes kept as they are.
void epaper_row_reverse_words(uint8_t *dst, const uint8_t *src, size_t n);

// Copy n bytes (even) with each 16-bit word in place but its 4 pixels
// reversed. The same as epaper_row_reverse_pixels followed by
// epaper_row_reverse_words, in one pass.
void epaper_row_reverse_pixels_in_words(uint8_t *dst, const uint8_t *src, size_t n);

// Copy one row of n bytes (even) for an IT8951 load: right_to_left panels
// (the ED103TC2) get the row's 16-bit words in reverse order, which the
// controller's little-endian load then completes to a full reversal; the
// panel's mirror reverses every pixel on top of that. With both set, only
// each word's pixels are reversed back.
void epaper_row_for_scan(uint8_t *dst, const uint8_t *src, size_t n, bool right_to_left,
                         bool mirror);

// Split a row of `width` pixels (a multiple of 8) into the two 1-bit planes a
// UC8179 takes in its 4-gray mode. Each 4-bit pixel is rounded to one of four
// levels, 0 = black .. 3 = white; old_plane gets the inverted low bit of the
// level and new_plane the inverted high bit, 8 pixels per byte with the first
// pixel in the top bit. With mirror set, the row is taken right to left.
// old_plane and new_plane each take width / 8 bytes.
void epaper_row_gray4_planes(uint8_t *old_plane, uint8_t *new_plane, const uint8_t *src,
                             size_t width, bool mirror);

// One row of `width` pixels (a multiple of 8) as the 1-bit plane a UC8179
// takes in black and white: a pixel is white (bit set) when its 4-bit value is
// 8 or more, 8 pixels per byte with the first pixel in the top bit. With
// mirror set, the row is taken right to left. dst takes width / 8 bytes.
void epaper_row_bw_plane(uint8_t *dst, const uint8_t *src, size_t width, bool mirror);

// One row of `width` pixels (a multiple of 4) for a panel in black, white,
// yellow and red: 2 bits per pixel, 4 pixels per byte with the first in the top
// bits, numbered as the inks 0..3. The inks it lacks, blue (5) and green (6),
// become black and unknown values white. With mirror set, the row is taken
// right to left. dst takes width / 4 bytes.
void epaper_row_bwry(uint8_t *dst, const uint8_t *src, size_t width, bool mirror);
