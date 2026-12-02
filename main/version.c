#include "version.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

int version_compare(const char *v1, const char *v2)
{
    // Skip 'v' prefix if present
    if (v1[0] == 'v')
        v1++;
    if (v2[0] == 'v')
        v2++;

    // Dev versions are always considered older than release versions
    bool v1_is_dev = version_is_dev(v1);
    bool v2_is_dev = version_is_dev(v2);

    if (v1_is_dev && !v2_is_dev) {
        return -1;  // v1 (dev) is older than v2 (release)
    }
    if (!v1_is_dev && v2_is_dev) {
        return 1;  // v1 (release) is newer than v2 (dev)
    }
    if (v1_is_dev && v2_is_dev) {
        return strcmp(v1, v2);  // Both dev, compare strings
    }

    // Parse version numbers for release versions
    int v1_major = 0, v1_minor = 0, v1_patch = 0;
    int v2_major = 0, v2_minor = 0, v2_patch = 0;

    sscanf(v1, "%d.%d.%d", &v1_major, &v1_minor, &v1_patch);
    sscanf(v2, "%d.%d.%d", &v2_major, &v2_minor, &v2_patch);

    if (v1_major != v2_major)
        return v1_major - v2_major;
    if (v1_minor != v2_minor)
        return v1_minor - v2_minor;
    return v1_patch - v2_patch;
}

bool version_is_dev(const char *version)
{
    return strncmp(version, "dev-", 4) == 0;
}
