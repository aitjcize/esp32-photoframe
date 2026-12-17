#pragma once

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

// A write-only FILE that stores at most `capacity` bytes, then fails with
// ENOSPC like a full filesystem. Buffered, as stdio on the device is: a
// short write may only surface at a later fwrite or at fclose.
FILE *limited_file_open(size_t capacity);

// Bytes stored by the last limited_file_open stream
size_t limited_file_stored(void);

#ifdef __cplusplus
}
#endif
