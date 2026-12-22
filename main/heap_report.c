#include "heap_report.h"

#include <stdio.h>

void heap_report_format(const heap_region_t *internal, const heap_region_t *psram, char *out,
                        size_t len)
{
    if (len == 0) {
        return;
    }
    int n = snprintf(out, len, "internal %zu free, %zu largest, %zu min", internal->free,
                     internal->largest, internal->min_free);
    if (n < 0 || (size_t) n >= len) {
        return;
    }
    if (psram->free == 0 && psram->largest == 0 && psram->min_free == 0) {
        return;
    }
    snprintf(out + n, len - n, "; psram %zu free, %zu largest, %zu min", psram->free,
             psram->largest, psram->min_free);
}
