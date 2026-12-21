#include "audio_chime.h"

esp_err_t audio_chime_play_pcm(const int16_t *samples, size_t frames, int channels,
                               uint32_t sample_rate, int volume)
{
    (void) samples;
    (void) frames;
    (void) channels;
    (void) sample_rate;
    (void) volume;
    return ESP_ERR_NOT_SUPPORTED;
}
