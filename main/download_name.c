#include "download_name.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdint.h>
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

void download_scope_of(const char *url, char *out)
{
    out[0] = '\0';
    const char *sep = url ? strstr(url, "://") : NULL;
    if (!sep) {
        return;
    }
    // FNV-1a over "scheme://host:port", lowercased
    const char *end = sep + 3;
    while (*end && *end != '/' && *end != '?' && *end != '#') {
        end++;
    }
    uint32_t h = 2166136261u;
    for (const char *p = url; p < end; p++) {
        h = (h ^ (uint8_t) tolower((unsigned char) *p)) * 16777619u;
    }
    snprintf(out, DOWNLOAD_SCOPE_LEN + 1, "%08" PRIx32, h);
}

void download_album_base_name(const char *scope, const char *image_id, long long now, char *out,
                              size_t size)
{
    // Distinct prefixes: a numeric id must not land on a time-based name
    if (!download_image_id_is_valid(image_id)) {
        snprintf(out, size, "download_%lld", now);
    } else if (scope && scope[0] != '\0') {
        // Its own prefix: no older download_id_ name can be the same
        snprintf(out, size, "download_sid_%s_%s", scope, image_id);
    } else {
        snprintf(out, size, "download_id_%s", image_id);
    }
}

static bool has_named(const char *downloads_dir, const char *scope, const char *image_id,
                      bool (*exists_fn)(const char *path))
{
    // The formats the album lists as images
    static const char *const exts[] = {".epdgz", ".bmp", ".png"};
    char base[DOWNLOAD_IMAGE_ID_MAX_LEN + DOWNLOAD_SCOPE_LEN + 16];
    download_album_base_name(scope, image_id, 0, base, sizeof(base));
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s%s", downloads_dir, base, exts[i]);
        if (exists_fn(path)) {
            return true;
        }
    }
    return false;
}

bool download_album_has_copy(const char *downloads_dir, const char *scope, const char *image_id,
                             const char *legacy_scope, bool (*exists_fn)(const char *path))
{
    if (!download_image_id_is_valid(image_id)) {
        return false;
    }
    bool scoped = scope && scope[0] != '\0';
    if (scoped && has_named(downloads_dir, scope, image_id, exists_fn)) {
        return true;
    }
    // The name before scopes: its server's, or a frame's without a scope
    bool legacy = !scoped || (legacy_scope && strcmp(legacy_scope, scope) == 0);
    return legacy && has_named(downloads_dir, NULL, image_id, exists_fn);
}
