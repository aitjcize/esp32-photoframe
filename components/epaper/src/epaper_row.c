#include "epaper_row.h"

#include <string.h>

static inline uint8_t swap_nibbles(uint8_t b)
{
    return (uint8_t) ((b << 4) | (b >> 4));
}

void epaper_row_reverse_pixels(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        dst[i] = swap_nibbles(src[n - 1 - i]);
    }
}

void epaper_row_reverse_words(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i + 1 < n; i += 2) {
        dst[i] = src[n - 2 - i];
        dst[i + 1] = src[n - 1 - i];
    }
}

void epaper_row_reverse_pixels_in_words(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i + 1 < n; i += 2) {
        dst[i] = swap_nibbles(src[i + 1]);
        dst[i + 1] = swap_nibbles(src[i]);
    }
}

void epaper_row_for_scan(uint8_t *dst, const uint8_t *src, size_t n, bool right_to_left,
                         bool mirror)
{
    if (right_to_left && mirror) {
        epaper_row_reverse_pixels_in_words(dst, src, n);
    } else if (right_to_left) {
        epaper_row_reverse_words(dst, src, n);
    } else if (mirror) {
        epaper_row_reverse_pixels(dst, src, n);
    } else {
        memcpy(dst, src, n);
    }
}

void epaper_row_gray4_planes(uint8_t *old_plane, uint8_t *new_plane, const uint8_t *src,
                             size_t width, bool mirror)
{
    for (size_t i = 0; i < width / 8; i++) {
        uint8_t lo = 0, hi = 0;
        for (size_t bit = 0; bit < 8; bit++) {
            size_t x = i * 8 + bit;
            if (mirror) {
                x = width - 1 - x;
            }
            uint8_t v = (x % 2 == 0) ? (src[x / 2] >> 4) : (src[x / 2] & 0x0F);
            uint8_t level = (uint8_t) ((v * 3 + 7) / 15);  // 0, 5, 10, 15 -> 0..3
            lo = (uint8_t) ((lo << 1) | (level & 1));
            hi = (uint8_t) ((hi << 1) | (level >> 1));
        }
        old_plane[i] = (uint8_t) ~lo;
        new_plane[i] = (uint8_t) ~hi;
    }
}

void epaper_row_bw_plane(uint8_t *dst, const uint8_t *src, size_t width, bool mirror)
{
    for (size_t i = 0; i < width / 8; i++) {
        uint8_t bits = 0;
        for (size_t bit = 0; bit < 8; bit++) {
            size_t x = i * 8 + bit;
            if (mirror) {
                x = width - 1 - x;
            }
            uint8_t v = (x % 2 == 0) ? (src[x / 2] >> 4) : (src[x / 2] & 0x0F);
            bits = (uint8_t) ((bits << 1) | (v >= 8 ? 1 : 0));
        }
        dst[i] = bits;
    }
}

void epaper_row_bwry(uint8_t *dst, const uint8_t *src, size_t width, bool mirror)
{
    for (size_t i = 0; i < width / 4; i++) {
        uint8_t packed = 0;
        for (size_t n = 0; n < 4; n++) {
            size_t x = i * 4 + n;
            if (mirror) {
                x = width - 1 - x;
            }
            uint8_t ink = (x % 2 == 0) ? (src[x / 2] >> 4) : (src[x / 2] & 0x0F);
            if (ink > 3) {
                ink = (ink == 5 || ink == 6) ? 0 : 1;
            }
            packed = (uint8_t) ((packed << 2) | ink);
        }
        dst[i] = packed;
    }
}
