#include "image_routes.h"

#include <dirent.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "http_upload.h"

static const char *TAG = "http_server";

const char *image_routes_request_filepath(const cJSON *root, const char **error)
{
    cJSON *filepath_obj = cJSON_GetObjectItem(root, "filepath");
    if (!filepath_obj || !cJSON_IsString(filepath_obj)) {
        *error = "Missing filepath";
        return NULL;
    }

    const char *filepath_str = filepath_obj->valuestring;

    if (!http_upload_path_is_safe(filepath_str)) {
        *error = "Invalid filepath";
        return NULL;
    }
    return filepath_str;
}

FILE *image_routes_open(const char *image_dir, const char *decoded_filename,
                        const char **content_type_out)
{
    char filepath[512];
    const char *content_type = "image/jpeg";

    // Filename can be "album/file.jpg" or just "file.jpg"
    // Build full path
    snprintf(filepath, sizeof(filepath), "%s/%s", image_dir, decoded_filename);

    // Detect content type from extension
    const char *ext = strrchr(decoded_filename, '.');
    if (ext) {
        if (strcasecmp(ext, ".png") == 0) {
            content_type = "image/png";
        } else if (strcasecmp(ext, ".bmp") == 0) {
            content_type = "image/bmp";
        }
    }

    FILE *fp = fopen(filepath, "rb");

    // If JPG doesn't exist and request was for .jpg, try .png then .bmp fallback
    if (!fp) {
        if (ext && strcasecmp(ext, ".jpg") == 0) {
            // Try .png fallback first
            char png_filename[256];
            strncpy(png_filename, decoded_filename, sizeof(png_filename) - 1);
            char *png_ext = strrchr(png_filename, '.');
            if (png_ext) {
                strcpy(png_ext, ".png");
            }

            snprintf(filepath, sizeof(filepath), "%s/%s", image_dir, png_filename);
            fp = fopen(filepath, "rb");
            if (fp) {
                content_type = "image/png";
                ESP_LOGW(TAG, "JPG thumbnail not found, serving PNG: %s", png_filename);
            } else {
                // Try .bmp fallback
                char bmp_filename[256];
                strncpy(bmp_filename, decoded_filename, sizeof(bmp_filename) - 1);
                char *bmp_ext = strrchr(bmp_filename, '.');
                if (bmp_ext) {
                    strcpy(bmp_ext, ".bmp");
                }

                snprintf(filepath, sizeof(filepath), "%s/%s", image_dir, bmp_filename);
                fp = fopen(filepath, "rb");
                if (fp) {
                    content_type = "image/bmp";
                    ESP_LOGW(TAG, "JPG thumbnail not found, serving BMP: %s", bmp_filename);
                }
            }
        }
    }

    *content_type_out = content_type;
    return fp;
}

void image_routes_thumbnail_name(const char *relpath, char *jpg_filename, size_t size)
{
    strncpy(jpg_filename, relpath, size - 1);
    jpg_filename[size - 1] = '\0';
    char *ext = strrchr(jpg_filename, '.');
    if (ext && (strcasecmp(ext, ".bmp") == 0 || strcasecmp(ext, ".png") == 0 ||
                strcasecmp(ext, ".epdgz") == 0)) {
        strcpy(ext, ".jpg");
    }
}

cJSON *image_routes_album_listing(const char *album_path, const char *decoded_album_name,
                                  bool ignore_case, image_listing_status_t *status)
{
    DIR *dir = opendir(album_path);
    if (!dir) {
        *status = IMAGE_LISTING_NO_DIRECTORY;
        return NULL;
    }

    // The thumbnails are ordinary entries of the directory being listed, so the
    // directory is walked once and the names are matched in memory. Before this,
    // every image was followed by a stat() to test whether its thumbnail existed,
    // and each stat() makes FAT walk the whole directory again: listing an album of
    // N photos cost N directory walks. On our device a 353-photo album stopped
    // answering within 180 s; the single pass below answers in 0.62 s.
    cJSON *response = cJSON_CreateArray();
    cJSON *thumbnails = cJSON_CreateArray();
    bool out_of_memory = !response || !thumbnails;
    struct dirent *entry;
    while (!out_of_memory && (entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_REG) {
            continue;
        }
        if (entry->d_name[0] == '.' && entry->d_name[1] == '_') {
            continue;
        }
        const char *ext = strrchr(entry->d_name, '.');
        if (!ext) {
            continue;
        }
        if (strcasecmp(ext, ".bmp") == 0 || strcasecmp(ext, ".png") == 0 ||
            strcasecmp(ext, ".epdgz") == 0) {
            // Filled before it joins the array, so a failure frees only this one
            cJSON *image_obj = cJSON_CreateObject();
            if (!image_obj || !cJSON_AddStringToObject(image_obj, "filename", entry->d_name) ||
                !cJSON_AddStringToObject(image_obj, "album", decoded_album_name) ||
                !cJSON_AddItemToArray(response, image_obj)) {
                cJSON_Delete(image_obj);
                out_of_memory = true;
            }
        } else if (strcasecmp(ext, ".jpg") == 0) {
            // Thumbnails are only ever reported as belonging to an image, so
            // collecting them all costs nothing when a stray .jpg is present.
            cJSON *name = cJSON_CreateString(entry->d_name);
            if (!name || !cJSON_AddItemToArray(thumbnails, name)) {
                cJSON_Delete(name);
                out_of_memory = true;
            }
        }
    }
    closedir(dir);

    // Each image's JPG thumbnail, whatever its own type, matched against the
    // names collected above instead of probed with one stat() per image. The
    // match follows the filesystem the way stat() did: FAT on the SD card
    // ignores case, LittleFS and memfs do not (Photo.png and photo.png can both
    // be there, each with its own thumbnail)
    if (!out_of_memory) {
        cJSON *image_obj;
        cJSON_ArrayForEach(image_obj, response)
        {
            const char *filename = cJSON_GetStringValue(cJSON_GetObjectItem(image_obj, "filename"));
            const char *ext = strrchr(filename, '.');
            char thumbnail_name[256];
            snprintf(thumbnail_name, sizeof(thumbnail_name), "%.*s.jpg", (int) (ext - filename),
                     filename);
            cJSON *thumbnail;
            cJSON_ArrayForEach(thumbnail, thumbnails)
            {
                if ((ignore_case ? strcasecmp(thumbnail->valuestring, thumbnail_name)
                                 : strcmp(thumbnail->valuestring, thumbnail_name)) == 0) {
                    if (!cJSON_AddStringToObject(image_obj, "thumbnail", thumbnail->valuestring)) {
                        out_of_memory = true;
                    }
                    break;
                }
            }
            if (out_of_memory) {
                break;
            }
        }
    }
    cJSON_Delete(thumbnails);

    if (out_of_memory) {
        cJSON_Delete(response);
        *status = IMAGE_LISTING_NO_MEMORY;
        return NULL;
    }
    *status = IMAGE_LISTING_OK;
    return response;
}
