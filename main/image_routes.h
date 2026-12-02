#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "cJSON.h"

// The file and listing logic behind the album image routes of http_server.c
// (/api/image, /api/delete_image, /api/display_image, /api/album/images),
// kept free of the HTTP server so it is host-tested against real
// directories.

// The "filepath" ("album/file.png") of a display or delete request body. NULL
// when missing or not a string ("Missing filepath"), or when it could leave
// the images folder ("Invalid filepath"); *error then holds the message.
const char *image_routes_request_filepath(const cJSON *root, const char **error);

// Open image_dir/relpath for serving, with its content type by extension
// (image/png, image/bmp, else image/jpeg). A missing .jpg thumbnail falls
// back to the image itself, the .png and then the .bmp of the same name.
// NULL when nothing is there.
FILE *image_routes_open(const char *image_dir, const char *relpath, const char **content_type);

// The thumbnail that goes with an album image: its name with a .bmp, .png or
// .epdgz extension replaced by .jpg; any other name is returned unchanged
void image_routes_thumbnail_name(const char *relpath, char *out, size_t out_size);

typedef enum {
    IMAGE_LISTING_OK,
    IMAGE_LISTING_NO_DIRECTORY,
    IMAGE_LISTING_NO_MEMORY,
} image_listing_status_t;

// The images of one album as a JSON array of {"filename", "album",
// "thumbnail"?}: the .bmp, .png and .epdgz files in album_path, each with
// the .jpg of the same name when there is one. ignore_case matches thumbnail
// names the way FAT does. NULL with *status saying why on failure.
cJSON *image_routes_album_listing(const char *album_path, const char *album_name, bool ignore_case,
                                  image_listing_status_t *status);
