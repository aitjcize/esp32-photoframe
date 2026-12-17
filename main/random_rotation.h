#pragma once

#include <stdbool.h>

#include "image_pick.h"

// One random rotation from storage: pick an image (every one once before any
// repeats, #114), show it, record it in the cycle's history, and recover from
// an image that won't display with one other. The album walk and the display
// are the caller's, so the policy is host-tested.

typedef enum {
    RANDOM_SHOWN,
    RANDOM_PANEL_DOWN,    // the panel failed or was busy: not the image's fault
    RANDOM_IMAGE_FAILED,  // the image couldn't be read or drawn
} random_show_result_t;

typedef struct {
    const char *history_path;
    const char *panel_image;  // on the panel now; "" or NULL for none
    void (*offer_all)(image_pick_t *pick, void *ctx);
    random_show_result_t (*show)(const char *path, void *ctx);
    void *ctx;
} random_rotation_t;

// Copies the image shown to `shown` (IMAGE_PICK_PATH_MAX bytes); false when
// nothing was shown
bool random_rotation_run(const random_rotation_t *r, char *shown);
