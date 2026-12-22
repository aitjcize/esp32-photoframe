#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t failures;
    uint32_t bytes;
    uint32_t caps;
} heap_failure_t;

// Start once at boot, before Wi-Fi. Keep panic evidence separate from this boot.
void heap_watch_start(bool after_panic);
heap_failure_t heap_watch_last(void);

// Append evidence from a matching panic boot only if the full note fits.
void heap_watch_annotate(char *reason, size_t capacity);
