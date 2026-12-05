#include "download_name.h"

#include <stdio.h>
#include <string.h>

bool download_image_id_is_valid(const char *id)
{
    if (!id) {
        return false;
    }
    size_t len = strlen(id);
    if (len == 0 || len > DOWNLOAD_IMAGE_ID_MAX_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = id[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool download_image_id_take(char *dst, const char *value)
{
    if (!download_image_id_is_valid(value)) {
        dst[0] = '\0';
        return false;
    }
    snprintf(dst, DOWNLOAD_IMAGE_ID_MAX_LEN + 1, "%s", value);
    return true;
}

void download_album_base_name(const char *image_id, long long now, char *out, size_t size)
{
    // Distinct prefixes: a numeric id must not land on a time-based name
    if (download_image_id_is_valid(image_id)) {
        snprintf(out, size, "download_id_%s", image_id);
    } else {
        snprintf(out, size, "download_%lld", now);
    }
}

bool download_album_has_copy(const char *downloads_dir, const char *image_id,
                             bool (*exists_fn)(const char *path))
{
    if (!download_image_id_is_valid(image_id)) {
        return false;
    }
    // The formats the album lists as images
    static const char *const exts[] = {".epdgz", ".bmp", ".png"};
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        char path[512];
        snprintf(path, sizeof(path), "%s/download_id_%s%s", downloads_dir, image_id, exts[i]);
        if (exists_fn(path)) {
            return true;
        }
    }
    return false;
}
