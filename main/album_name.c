#include "album_name.h"

#include <string.h>

bool album_name_is_valid(const char *name)
{
    if (!name || name[0] == '\0' || name[0] == '.') {
        return false;
    }
    if (strlen(name) > ALBUM_NAME_MAX_LEN) {
        return false;
    }
    return strpbrk(name, "/\\") == NULL;
}
