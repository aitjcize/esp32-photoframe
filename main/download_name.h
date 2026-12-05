#pragma once

#include <stdbool.h>
#include <stddef.h>

// Naming of the Downloads album copies of fetched images, kept free of
// ESP-IDF so it is host-tested.

// Longest X-Image-Id the frame accepts
#define DOWNLOAD_IMAGE_ID_MAX_LEN 64

// Whether `id` can name an album copy: 1..DOWNLOAD_IMAGE_ID_MAX_LEN of [A-Za-z0-9_-]
bool download_image_id_is_valid(const char *id);

// Takes an X-Image-Id header value into `dst` (DOWNLOAD_IMAGE_ID_MAX_LEN + 1
// bytes), or clears it when the value is unusable. Returns whether it was taken.
bool download_image_id_take(char *dst, const char *value);

// The album copy's name without extension: download_id_<image_id> when the id
// is valid, else download_<now>
void download_album_base_name(const char *image_id, long long now, char *out, size_t size);

// Whether `downloads_dir` already holds a copy of the photo `image_id` names,
// in any album image format; false without a valid id
bool download_album_has_copy(const char *downloads_dir, const char *image_id,
                             bool (*exists_fn)(const char *path));
