#include "image_pick.h"

#include <string.h>

static bool same_path(const char *a, const char *b)
{
    return a && b && strcmp(a, b) == 0;
}

static void set_path(image_pick_t *pick, const char *path)
{
    strncpy(pick->path, path, sizeof(pick->path) - 1);
    pick->path[sizeof(pick->path) - 1] = '\0';
}

static void set_shown_path(image_pick_t *pick, const char *path)
{
    strncpy(pick->shown_path, path, sizeof(pick->shown_path) - 1);
    pick->shown_path[sizeof(pick->shown_path) - 1] = '\0';
}

void image_pick_init(image_pick_t *pick, const char *avoid, const char *exclude)
{
    memset(pick, 0, sizeof(*pick));
    pick->avoid = (avoid && avoid[0]) ? avoid : NULL;
    pick->exclude = (exclude && exclude[0]) ? exclude : NULL;
}

void image_pick_use_history(image_pick_t *pick, const uint32_t *shown, size_t count)
{
    pick->shown = shown;
    pick->shown_count = shown ? count : 0;
}

uint32_t image_pick_hash(const char *path)
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *) path; *p; p++) {
        h = (h ^ *p) * 16777619u;
    }
    return h;
}

static bool was_shown(const image_pick_t *pick, const char *path)
{
    if (pick->shown_count == 0) {
        return false;
    }
    uint32_t h = image_pick_hash(path);
    size_t lo = 0, hi = pick->shown_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (pick->shown[mid] < h) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < pick->shown_count && pick->shown[lo] == h;
}

void image_pick_offer(image_pick_t *pick, const char *path, uint32_t random)
{
    if (same_path(path, pick->exclude)) {
        return;
    }
    if (same_path(path, pick->avoid)) {
        pick->avoid_seen = true;
        return;
    }
    // The n-th candidate replaces the pick with probability 1/n, which leaves
    // every candidate equally likely once the walk is done. Unshown and shown
    // images are sampled apart, so an unshown one wins whenever there is one.
    uint32_t shown_before = pick->candidates - pick->fresh;
    pick->candidates++;
    if (was_shown(pick, path)) {
        if (random % (shown_before + 1) == 0) {
            set_shown_path(pick, path);
        }
    } else {
        pick->fresh++;
        if (random % pick->fresh == 0) {
            set_path(pick, path);
        }
    }
}

const char *image_pick_finish(image_pick_t *pick)
{
    pick->new_cycle = pick->fresh == 0;
    if (pick->fresh > 0) {
        return pick->path;
    }
    if (pick->candidates > 0) {
        set_path(pick, pick->shown_path);
        return pick->path;
    }
    if (pick->avoid_seen) {
        set_path(pick, pick->avoid);
        return pick->path;
    }
    return NULL;
}
