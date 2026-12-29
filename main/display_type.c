#include "display_type.h"

#include <string.h>

int display_type_gray_levels(const char *type)
{
    if (!type) {
        return 0;
    }
    if (strcmp(type, "gc16") == 0) {
        return 16;
    }
    if (strcmp(type, "gc4") == 0) {
        return 4;
    }
    if (strcmp(type, "bw") == 0) {
        return 2;
    }
    return 0;
}

bool display_type_is_gray(const char *type)
{
    return display_type_gray_levels(type) > 0;
}

bool display_type_has_blue_green(const char *type)
{
    return !display_type_is_gray(type) && !(type && strcmp(type, "bwry") == 0);
}

int display_type_gray_step(const char *type)
{
    int levels = display_type_gray_levels(type);
    return levels > 1 ? 15 / (levels - 1) : 1;
}

uint8_t display_type_ink_to_gray(uint8_t ink)
{
    // Relative luminance of the ink's sRGB color, as a 4-bit level
    static const uint8_t GRAY[16] = {
        [0] = 0,   // black
        [1] = 15,  // white
        [2] = 14,  // yellow
        [3] = 3,   // red
        [4] = 15,  // (unused)
        [5] = 1,   // blue
        [6] = 11,  // green
        [7] = 15,  [8] = 15,  [9] = 15,  [10] = 15, [11] = 15,
        [12] = 15, [13] = 15, [14] = 15, [15] = 15,
    };
    return GRAY[ink & 0x0F];
}

void display_type_inks_to_grays(uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t) ((display_type_ink_to_gray(buf[i] >> 4) << 4) |
                            display_type_ink_to_gray(buf[i] & 0x0F));
    }
}

bool display_type_adapt_stored(uint8_t *buf, size_t len, const char *type)
{
    int levels = display_type_gray_levels(type);
    if (levels == 16) {
        return false;
    }
    // Which values the picture holds, as a bit mask
    uint16_t seen = 0;
    for (size_t i = 0; i < len; i++) {
        seen |= (uint16_t) ((1u << (buf[i] >> 4)) | (1u << (buf[i] & 0x0F)));
    }
    const uint16_t ink_only = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 6);
    const uint16_t above_inks = 0xFF80;  // 7..15
    if (levels > 0) {
        // Gray panel: a picture of inks holds some the gray levels never use
        if ((seen & ink_only) && !(seen & above_inks) && !(seen & (1u << 4))) {
            display_type_inks_to_grays(buf, len);
            return true;
        }
        return false;
    }
    // Color panel: a gray picture holds values past the inks; light grays
    // become white ink, dark ones black
    if (seen & above_inks) {
        for (size_t i = 0; i < len; i++) {
            uint8_t hi = (buf[i] >> 4) >= 8 ? 1 : 0;
            uint8_t lo = (buf[i] & 0x0F) >= 8 ? 1 : 0;
            buf[i] = (uint8_t) ((hi << 4) | lo);
        }
        return true;
    }
    return false;
}
