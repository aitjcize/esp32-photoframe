#include "wav_header.h"

#include <stdbool.h>
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) |
           ((uint32_t) p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t) (p[0] | (p[1] << 8));
}

wav_result_t wav_parse(const uint8_t *buf, size_t len, uint32_t max_ms, wav_info_t *out)
{
    if (buf == NULL || out == NULL || len < 12 || memcmp(buf, "RIFF", 4) != 0 ||
        memcmp(buf + 8, "WAVE", 4) != 0) {
        return WAV_ERR_NOT_WAV;
    }

    bool have_fmt = false;
    size_t pos = 12;
    while (pos + 8 <= len) {
        const uint8_t *chunk = buf + pos;
        uint32_t size = le32(chunk + 4);
        size_t body = pos + 8;

        if (memcmp(chunk, "fmt ", 4) == 0) {
            if (size < 16 || body + 16 > len) {
                return WAV_ERR_NOT_WAV;
            }
            uint16_t format = le16(buf + body);
            uint16_t channels = le16(buf + body + 2);
            uint32_t rate = le32(buf + body + 4);
            uint16_t bits = le16(buf + body + 14);
            // WAVE_FORMAT_EXTENSIBLE carries PCM in its sub-format GUID
            if (format == 0xFFFE && size >= 40 && body + 26 <= len) {
                format = le16(buf + body + 24);
            }
            if (format != 1 || bits != 16 || channels < 1 || channels > 2 || rate < WAV_MIN_RATE ||
                rate > WAV_MAX_RATE) {
                return WAV_ERR_FORMAT;
            }
            out->sample_rate = rate;
            out->channels = channels;
            have_fmt = true;
        } else if (memcmp(chunk, "data", 4) == 0) {
            if (!have_fmt) {
                return WAV_ERR_NO_DATA;
            }
            size_t frame = (size_t) out->channels * 2;
            size_t available = len - body;  // a truncated file plays what it has
            size_t bytes = size < available ? size : available;
            if (max_ms > 0) {
                size_t limit = (size_t) ((uint64_t) out->sample_rate * max_ms / 1000) * frame;
                if (bytes > limit) {
                    bytes = limit;
                }
            }
            bytes -= bytes % frame;
            if (bytes == 0) {
                return WAV_ERR_NO_DATA;
            }
            out->data_offset = body;
            out->data_bytes = bytes;
            return WAV_OK;
        }

        // Chunks are padded to an even size
        uint64_t next = (uint64_t) body + size + (size & 1);
        if (next > len) {
            return WAV_ERR_NOT_WAV;
        }
        pos = (size_t) next;
    }
    return WAV_ERR_NO_DATA;
}
