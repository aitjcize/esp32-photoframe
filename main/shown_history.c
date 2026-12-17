#include "shown_history.h"

#include <stdio.h>
#include <stdlib.h>

static int compare_hash(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *) a, y = *(const uint32_t *) b;
    return (x > y) - (x < y);
}

uint32_t *shown_history_load(const char *path, size_t *count)
{
    *count = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }
    // Only as much as the cycle has shown so far
    long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
    size_t cap = size > 0 ? (size_t) size / sizeof(uint32_t) : 0;
    if (cap > SHOWN_HISTORY_MAX) {
        cap = SHOWN_HISTORY_MAX;
    }
    uint32_t *hashes = cap > 0 ? malloc(cap * sizeof(uint32_t)) : NULL;
    if (!hashes || fseek(fp, 0, SEEK_SET) != 0) {
        free(hashes);
        fclose(fp);
        return NULL;
    }
    // A write cut short leaves a partial entry at the end; fread drops it
    size_t n = fread(hashes, sizeof(uint32_t), cap, fp);
    fclose(fp);
    if (n == 0) {
        free(hashes);
        return NULL;
    }
    qsort(hashes, n, sizeof(uint32_t), compare_hash);
    *count = n;
    return hashes;
}

bool shown_history_record(const char *path, uint32_t hash, bool new_cycle)
{
    FILE *fp = fopen(path, new_cycle ? "wb" : "ab");
    if (!fp) {
        return false;
    }
    if (!new_cycle) {
        // An append stream's position is only defined once it is at the end
        long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
        if (size >= (long) (SHOWN_HISTORY_MAX * sizeof(uint32_t))) {
            // A full history starts over instead of growing
            fclose(fp);
            fp = fopen(path, "wb");
        } else if (size > 0 && size % sizeof(uint32_t) != 0) {
            // A write cut short left part of an entry: appending after it
            // would misalign every later one, so keep the whole entries
            fclose(fp);
            size_t count = 0;
            uint32_t *kept = shown_history_load(path, &count);
            fp = fopen(path, "wb");
            if (fp && count > 0 && fwrite(kept, sizeof(uint32_t), count, fp) != count) {
                fclose(fp);
                fp = NULL;
            }
            free(kept);
        }
        if (!fp) {
            return false;
        }
    }
    bool ok = fwrite(&hash, sizeof(hash), 1, fp) == 1;
    return fclose(fp) == 0 && ok;
}
