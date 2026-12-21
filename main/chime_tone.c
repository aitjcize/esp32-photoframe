#include "chime_tone.h"

#include <math.h>

#define TONE_SECONDS 1.5f
#define NOTE_GAP_S 0.16f
#define DECAY_S 0.32f
#define ATTACK_S 0.004f
#define FADE_S 0.08f
#define PEAK 0.5f

static const float notes_hz[] = {1046.50f, 1318.51f, 1567.98f};  // C6 E6 G6

size_t chime_tone_frames(uint32_t rate)
{
    return (size_t) (TONE_SECONDS * (float) rate);
}

void chime_tone_render(int16_t *out, size_t frames, uint32_t rate)
{
    const float two_pi = 6.2831853f;
    const size_t n_notes = sizeof(notes_hz) / sizeof(notes_hz[0]);
    // The notes overlap: scale so their sum stays under PEAK
    const float scale = PEAK * 32767.0f / 2.0f;

    for (size_t i = 0; i < frames; i++) {
        float t = (float) i / (float) rate;
        float sample = 0.0f;
        for (size_t n = 0; n < n_notes; n++) {
            float start = NOTE_GAP_S * (float) n;
            if (t < start) {
                continue;
            }
            float u = t - start;
            float envelope = expf(-u / DECAY_S);
            if (u < ATTACK_S) {
                envelope *= u / ATTACK_S;
            }
            // A bell: the fundamental and a quieter, faster-dying inharmonic partial
            float f = notes_hz[n];
            sample += envelope * (sinf(two_pi * f * u) + 0.25f * expf(-u / (DECAY_S * 0.4f)) *
                                                             sinf(two_pi * f * 2.76f * u));
        }
        float remaining = (float) (frames - i) / (float) rate;
        if (remaining < FADE_S) {
            sample *= remaining / FADE_S;
        }
        float v = sample * scale;
        if (v > 32767.0f) {
            v = 32767.0f;
        } else if (v < -32768.0f) {
            v = -32768.0f;
        }
        out[i] = (int16_t) lrintf(v);
    }
}
