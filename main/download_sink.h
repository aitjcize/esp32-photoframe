#ifndef DOWNLOAD_SINK_H
#define DOWNLOAD_SINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

// Writes a download into its file, and notices when storage can't hold it.
// After the first failed write nothing more is written: on a full LittleFS
// each further write costs a scan of the whole filesystem, and a large image
// then held the fetch (and the HTTP server) for tens of minutes.
typedef struct {
    FILE *file;
    size_t written;
    bool failed;     // some of the body never reached storage
    bool too_large;  // refused up front: the announced size exceeds the free space
} download_sink_t;

void download_sink_open(download_sink_t *sink, FILE *file);

// The response's Content-Length; free_bytes < 0 when the free space is unknown
void download_sink_expect(download_sink_t *sink, long long content_length, long long free_bytes);

// false once the body can no longer be stored
bool download_sink_write(download_sink_t *sink, const void *data, size_t len);

// Closes the file; false when any of the body failed to reach storage
bool download_sink_close(download_sink_t *sink);

// Whether the image response was lost to storage: final, and no retry helps,
// whether or not the transfer then also failed (the rest of the body is only
// drained, and a connection can drop meanwhile)
bool download_sink_storage_failed(const download_sink_t *sink, int status_code);

#endif
