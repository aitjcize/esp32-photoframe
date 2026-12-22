#ifndef CHIME_POLICY_H
#define CHIME_POLICY_H

#include <stdbool.h>

// The chime played after a new picture from a server that asks for it
// (X-Photoframe-Chime). ESP-IDF-free so the host tests can run it.

#define CHIME_VOLUME_DEFAULT 70
#define CHIME_VOLUME_MAX 100

// Whether an X-Photoframe-Chime header value asks for the chime: "1", "true",
// "yes" or "on", any case, surrounding spaces ignored.
bool chime_header_requests(const char *value);

// Whether to play: the server asked, this fetch redrew the panel (a 304 or a
// failed decode never chimes) and the volume isn't 0. Quiet hours are the
// server's business: it just doesn't ask.
bool chime_should_play(bool requested, bool redrawn, int volume);

// A stored or requested volume brought into 0..CHIME_VOLUME_MAX.
int chime_volume_clamp(int volume);

#endif
