#ifndef CHIME_H
#define CHIME_H

// Play the chime now and return when it's done: chime.wav from the storage
// root if it is a WAV the frame can play (16-bit PCM, up to 3 s), the
// built-in tone otherwise. Silent at chime_volume 0 and on boards without a
// speaker.
void chime_play(void);

#endif
