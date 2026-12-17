#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Picks one image uniformly at random while the caller walks the albums
// (reservoir sampling), so a random rotation needs one path buffer however
// many images there are, instead of a list of every path (#165).
//
// Each image is offered once with a fresh random number. `avoid` (the image on
// the panel now) is picked only when nothing else is offered; `exclude` (an
// image that just failed to display) is never picked. Either may be NULL.
// With a history of what this cycle already showed (#114), an image not yet
// shown is preferred; once every image was shown, a new cycle starts.
//
// Kept free of ESP-IDF headers so the selection is host-tested.

#define IMAGE_PICK_PATH_MAX 512

typedef struct {
    const char *avoid;
    const char *exclude;
    const uint32_t *shown;  // sorted image_pick_hash()es of this cycle's images
    size_t shown_count;
    uint32_t candidates;  // images offered that may be picked
    uint32_t fresh;       // of those, not yet shown this cycle
    bool avoid_seen;
    bool new_cycle;  // set by finish: every image had been shown
    char path[IMAGE_PICK_PATH_MAX];
    char shown_path[IMAGE_PICK_PATH_MAX];  // the pick among the already shown
} image_pick_t;

void image_pick_init(image_pick_t *pick, const char *avoid, const char *exclude);

// What this cycle already showed, sorted ascending; it must outlive the pick
void image_pick_use_history(image_pick_t *pick, const uint32_t *shown, size_t count);

// The history's name for an image (FNV-1a of its path)
uint32_t image_pick_hash(const char *path);

// Offer the next image; `random` is any uniformly distributed 32-bit value
void image_pick_offer(image_pick_t *pick, const char *path, uint32_t random);

// The picked path (owned by `pick`, valid until it is re-initialized), or NULL
// when no image was offered. Sets new_cycle when no unshown image was left.
const char *image_pick_finish(image_pick_t *pick);
