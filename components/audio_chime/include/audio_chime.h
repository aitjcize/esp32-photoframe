#ifndef AUDIO_CHIME_H
#define AUDIO_CHIME_H

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Play 16-bit PCM (mono or stereo, interleaved) at volume 0..100 and return
// once it has played. The codec and amplifier are powered only for the
// clip; afterwards the amplifier enable pin is held low, through deep sleep
// too.
//
// ESP_ERR_NOT_SUPPORTED on a board without audio, ESP_ERR_NOT_FOUND when the
// codec doesn't answer on I2C (its rail is off, or no codec fitted).
esp_err_t audio_chime_play_pcm(const int16_t *samples, size_t frames, int channels,
                               uint32_t sample_rate, int volume);

#endif
