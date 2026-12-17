#include "download_sink.h"

void download_sink_open(download_sink_t *sink, FILE *file)
{
    sink->file = file;
    sink->written = 0;
    sink->failed = false;
    sink->too_large = false;
}

void download_sink_expect(download_sink_t *sink, long long content_length, long long free_bytes)
{
    if (free_bytes >= 0 && content_length > free_bytes) {
        sink->failed = true;
        sink->too_large = true;
    }
}

bool download_sink_write(download_sink_t *sink, const void *data, size_t len)
{
    if (sink->failed) {
        return false;
    }
    size_t n = fwrite(data, 1, len, sink->file);
    sink->written += n;
    if (n != len) {
        sink->failed = true;
    }
    return !sink->failed;
}

bool download_sink_storage_failed(const download_sink_t *sink, int status_code)
{
    return status_code == 200 && sink->failed;
}

bool download_sink_close(download_sink_t *sink)
{
    if (!sink->file) {
        return !sink->failed;
    }
    // Buffered bytes only reach storage here
    if (fclose(sink->file) != 0) {
        sink->failed = true;
    }
    sink->file = NULL;
    return !sink->failed;
}
