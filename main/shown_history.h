#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The images random rotation has shown this cycle (#114), as image_pick_hash()es
// in a file on storage: 4 bytes appended per rotation, rewritten when a cycle
// starts over. Kept free of ESP-IDF headers so it is host-tested.

// A longer history starts over rather than growing (16 KB)
#define SHOWN_HISTORY_MAX 4096

// The history, sorted ascending (caller frees), or NULL with *count 0 when
// there is none
uint32_t *shown_history_load(const char *path, size_t *count);

// Records an image just shown; with new_cycle the history restarts with it
bool shown_history_record(const char *path, uint32_t hash, bool new_cycle);
