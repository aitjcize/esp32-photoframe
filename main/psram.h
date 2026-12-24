#pragma once

#include <stdint.h>

#include "esp_heap_caps.h"

// cJSON's allocator: a parsed document is thousands of small pieces, which
// malloc() puts in internal RAM
static inline void *psram_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}

// Large byte buffers would otherwise compete with Wi-Fi for internal RAM.
// Let IDF try the normal heap before it reports a failed allocation.
static inline void *psram_calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    // IDF reports only the element size to the allocation failure hook.
    return heap_caps_calloc_prefer(1, count * size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}
