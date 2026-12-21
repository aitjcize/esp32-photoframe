#ifndef CHIME_TONE_H
#define CHIME_TONE_H

#include <stddef.h>
#include <stdint.h>

// The built-in chime, played when the storage has no chime.wav: three soft
// bell notes rising (C6, E6, G6), about 1.5 s. ESP-IDF-free so the host tests
// can run it.

#define CHIME_TONE_RATE 16000

// Frames (mono samples) the chime takes at this rate.
size_t chime_tone_frames(uint32_t rate);

// Render the chime, mono 16-bit, into out (chime_tone_frames(rate) samples).
// It starts and ends at silence and peaks at about half of full scale; the
// codec sets the loudness.
void chime_tone_render(int16_t *out, size_t frames, uint32_t rate);

#endif
