// Host-test stub for esp_heap_caps.h — caps are ignored; everything is plain
// malloc so leak checkers still work.
#pragma once

#include <stdint.h>
#include <stdlib.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MALLOC_CAP_SPIRAM (1U << 10)
#define MALLOC_CAP_INTERNAL (1U << 11)
#define MALLOC_CAP_8BIT (1U << 2)
#define MALLOC_CAP_DMA 0
#define MALLOC_CAP_DEFAULT (1U << 12)

typedef void (*esp_alloc_failed_hook_t)(size_t, uint32_t, const char *);
esp_err_t heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t hook);

#ifdef TEST_HEAP_PREFER
void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...);
void *heap_caps_malloc_prefer(size_t size, size_t num, ...);
#else
static inline void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...)
{
    (void) num;
    return calloc(n, size);
}

static inline void *heap_caps_malloc_prefer(size_t size, size_t num, ...)
{
    (void) num;
    return malloc(size);
}
#endif

static inline void *heap_caps_malloc(size_t size, unsigned caps)
{
    (void) caps;
    return malloc(size);
}

static inline void *heap_caps_calloc(size_t n, size_t size, unsigned caps)
{
    (void) caps;
    return calloc(n, size);
}

static inline void *heap_caps_realloc(void *ptr, size_t size, unsigned caps)
{
    (void) caps;
    return realloc(ptr, size);
}

// A board with PSRAM, unless the test says otherwise
static inline size_t heap_caps_get_total_size(unsigned caps)
{
    return (caps & MALLOC_CAP_SPIRAM) && getenv("TEST_NO_PSRAM") ? 0 : 8 << 20;
}

static inline void heap_caps_free(void *ptr)
{
    free(ptr);
}

#ifdef __cplusplus
}
#endif
