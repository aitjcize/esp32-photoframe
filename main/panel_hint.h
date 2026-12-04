#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The panel the web flasher was told is fitted, on a board that drives more
// than one: the flasher writes it to the "panel" partition next to the
// firmware, because a new frame whose panel the default driver can't draw on
// could otherwise never show its setup screen. Read once at boot.
//
// The image: PANEL_HINT_MAGIC, then the panel id and a NUL, the rest of the
// 4 KiB sector erased (0xFF). scripts/generate_manifests.py writes it.
#define PANEL_HINT_MAGIC "PFPANEL1"
#define PANEL_HINT_MAGIC_LEN 8

// The panel id in an image of len bytes, into id (id_len bytes); false if it
// holds none (erased, or anything else)
bool panel_hint_parse(const uint8_t *data, size_t len, char *id, size_t id_len);

// The panel id the flasher left; false when there is none, or no "panel"
// partition (a frame updated over the air keeps the partition table it had)
bool panel_hint_read(char *id, size_t id_len);

// Erase it, once the choice is stored (or isn't one of the board's), so it is
// taken only once and a panel chosen later in the web UI isn't overridden
void panel_hint_clear(void);
