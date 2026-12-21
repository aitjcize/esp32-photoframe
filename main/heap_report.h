#pragma once

#include <stddef.h>

// Free memory by region. Internal RAM and PSRAM are reported apart: the total
// (esp_get_free_heap_size) is mostly PSRAM, so it hides internal RAM running
// out, which Wi-Fi, esp_timer and task stacks need.
//
// Kept free of ESP-IDF headers so the formatting is host-tested.

#define HEAP_REPORT_LINE_MAX 160

typedef struct {
    size_t free;
    size_t largest;   // largest free block
    size_t min_free;  // lowest free since boot
} heap_region_t;

// "internal 41236 free, 30720 largest, 18044 min; psram ..." The psram part
// is left out when psram has nothing at all (a board without it).
void heap_report_format(const heap_region_t *internal, const heap_region_t *psram, char *out,
                        size_t len);
