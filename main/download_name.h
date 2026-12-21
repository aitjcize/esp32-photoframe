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

// The server a photo came from, as 8 hex digits of its scheme, host and port
// (DOWNLOAD_SCOPE_LEN + 1 bytes): two servers may use the same ids. "" without
// a URL.
#define DOWNLOAD_SCOPE_LEN 8
void download_scope_of(const char *url, char *out);

// The album copy's name without extension: download_sid_<scope>_<image_id>
// when the id is valid (download_id_<image_id> without a scope), else
// download_<now>
void download_album_base_name(const char *scope, const char *image_id, long long now, char *out,
                              size_t size);

// Whether `downloads_dir` already holds a copy of the photo `image_id` names
// from that scope's server, in any album image format. A copy saved before
// scopes counts for the server it came from, `legacy_scope` (the image URL's
// then), only. False without a valid id.
bool download_album_has_copy(const char *downloads_dir, const char *scope, const char *image_id,
                             const char *legacy_scope, bool (*exists_fn)(const char *path));
