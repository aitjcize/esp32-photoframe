#include <string.h>

#include "panel_hint.h"

bool panel_hint_parse(const uint8_t *data, size_t len, char *id, size_t id_len)
{
    if (!data || len <= PANEL_HINT_MAGIC_LEN || id_len == 0 ||
        memcmp(data, PANEL_HINT_MAGIC, PANEL_HINT_MAGIC_LEN) != 0) {
        return false;
    }
    const char *start = (const char *) data + PANEL_HINT_MAGIC_LEN;
    size_t max = len - PANEL_HINT_MAGIC_LEN;
    size_t n = strnlen(start, max);
    if (n == 0 || n == max || n >= id_len) {
        return false;  // empty, unterminated, or too long for an id
    }
    for (size_t i = 0; i < n; i++) {
        char c = start[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    memcpy(id, start, n + 1);
    return true;
}
