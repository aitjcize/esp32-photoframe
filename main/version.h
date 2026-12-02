#pragma once

#include <stdbool.h>

// Compare firmware versions ("v1.2.3", "1.2.3", "dev-<hash>"): negative, zero
// or positive as v1 is older than, the same as or newer than v2. A dev build is
// older than any release; two dev builds compare as strings.
int version_compare(const char *v1, const char *v2);

// Whether version names a development build ("dev-<hash>") rather than a
// release
bool version_is_dev(const char *version);
