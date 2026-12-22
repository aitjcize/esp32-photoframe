#ifndef WAV_HEADER_H
#define WAV_HEADER_H

#include <stddef.h>
#include <stdint.h>

// RIFF/WAVE parsing for the chime: 16-bit PCM only, mono or stereo,
// 8-48 kHz. ESP-IDF-free so the host tests can run it.

#define WAV_MIN_RATE 8000
#define WAV_MAX_RATE 48000

typedef enum {
    WAV_OK = 0,
    WAV_ERR_NOT_WAV,  // not RIFF/WAVE, or a chunk runs past the end
    WAV_ERR_FORMAT,   // not 16-bit PCM, or channels/rate out of range
    WAV_ERR_NO_DATA,  // no fmt or data chunk, or no whole frame of audio
} wav_result_t;

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    size_t data_offset;  // where the samples start in the buffer
    size_t data_bytes;   // whole frames only, at most max_ms of them
} wav_info_t;

// Parse a WAV file held in buf. Samples a truncated file doesn't have, and
// audio past max_ms (0: no limit), are left out of data_bytes.
wav_result_t wav_parse(const uint8_t *buf, size_t len, uint32_t max_ms, wav_info_t *out);

#endif
