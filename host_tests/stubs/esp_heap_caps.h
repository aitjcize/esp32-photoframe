// Host-test stub for esp_heap_caps.h — caps are ignored; everything is plain
// malloc so leak checkers still work.
#pragma once

#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MALLOC_CAP_SPIRAM (1U << 10)
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
#define MALLOC_CAP_DMA 0
#define MALLOC_CAP_DEFAULT (1U << 12)

#ifdef TEST_HEAP_PREFER
void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...);
#else
static inline void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...)
{
    (void) num;
    return calloc(n, size);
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

static inline void heap_caps_free(void *ptr)
{
    free(ptr);
}

#ifdef __cplusplus
}
#endif
