#include "chime_policy.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

bool chime_header_requests(const char *value)
{
    if (value == NULL) {
        return false;
    }
    while (isspace((unsigned char) *value)) {
        value++;
    }
    size_t len = strlen(value);
    while (len > 0 && isspace((unsigned char) value[len - 1])) {
        len--;
    }
    static const char *const yes[] = {"1", "true", "yes", "on"};
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++) {
        if (len == strlen(yes[i]) && strncasecmp(value, yes[i], len) == 0) {
            return true;
        }
    }
    return false;
}

bool chime_should_play(bool requested, bool redrawn, int volume)
{
    return requested && redrawn && chime_volume_clamp(volume) > 0;
}

int chime_volume_clamp(int volume)
{
    if (volume < 0) {
        return 0;
    }
    if (volume > CHIME_VOLUME_MAX) {
        return CHIME_VOLUME_MAX;
    }
    return volume;
}
