#pragma once

#include <stdbool.h>

// Longest album name, in bytes: the HTTP handlers read names into 128-byte
// buffers, and IMAGE_DIRECTORY "/" name must fit a 256-byte path
#define ALBUM_NAME_MAX_LEN 127

// Whether `name` can name an album: a single directory directly under
// IMAGE_DIRECTORY. No '/' or '\', and not starting with '.' -- which rules out
// "." and "..", the names that would reach the folder above (deleting an
// album named ".." emptied the root of the SD card), and hidden entries the
// album listing skips anyway. No ".." anywhere, as the image routes refuse
// any path containing it.
bool album_name_is_valid(const char *name);
