#include "image_routes.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "album_name.h"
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

const char *image_routes_busy_message(bool installing_update, bool display_busy)
{
    if (installing_update) {
        return "Installing a firmware update, try again in a minute";
    }
    return display_busy ? "Display is currently updating, please wait" : NULL;
}

FILE *image_routes_open(const char *image_dir, const char *decoded_filename,
                        const char **content_type_out)
{
    char filepath[512];
    const char *content_type = "image/jpeg";

    // Filename can be "album/file.jpg" or just "file.jpg"
    snprintf(filepath, sizeof(filepath), "%s/%s", image_dir, decoded_filename);

    const char *ext = strrchr(decoded_filename, '.');
    if (ext) {
        if (strcasecmp(ext, ".png") == 0) {
            content_type = "image/png";
        } else if (strcasecmp(ext, ".bmp") == 0) {
            content_type = "image/bmp";
        }
    }

    FILE *fp = fopen(filepath, "rb");

    // A missing .jpg thumbnail falls back to the .png, then the .bmp
    if (!fp) {
        if (ext && strcasecmp(ext, ".jpg") == 0) {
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

    // Walk the directory once and match thumbnails in memory: a stat() per image
    // makes FAT rescan the directory, which timed out on a 353-photo album.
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
            // Only reported via their image, so a stray .jpg is harmless
            cJSON *name = cJSON_CreateString(entry->d_name);
            if (!name || !cJSON_AddItemToArray(thumbnails, name)) {
                cJSON_Delete(name);
                out_of_memory = true;
            }
        }
    }
    closedir(dir);

    // FAT on the SD card ignores case; LittleFS and memfs do not (Photo.png and
    // photo.png can both exist, each with its own thumbnail)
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

static bool is_album_image(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (strcasecmp(ext, ".bmp") == 0 || strcasecmp(ext, ".png") == 0 ||
                   strcasecmp(ext, ".epdgz") == 0);
}

typedef struct {
    bool other_image;  // an album image other than the one moving has the name
    char thumb[256];   // the .jpg the listing would pair with it, or ""
} stem_scan_t;

// What in album_path shares image_name's name before the extension, matched
// the way image_routes_album_listing() does
static bool scan_stem(const char *album_path, const char *image_name, bool ignore_case,
                      stem_scan_t *out)
{
    out->other_image = false;
    out->thumb[0] = '\0';
    DIR *dir = opendir(album_path);
    if (!dir) {
        return false;
    }
    size_t stem_len = strrchr(image_name, '.') - image_name;
    char thumb_name[256];
    snprintf(thumb_name, sizeof(thumb_name), "%.*s.jpg", (int) stem_len, image_name);
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_REG) {
            continue;
        }
        const char *name = entry->d_name;
        if ((ignore_case ? strcasecmp(name, thumb_name) : strcmp(name, thumb_name)) == 0) {
            snprintf(out->thumb, sizeof(out->thumb), "%s", name);
            continue;
        }
        if (!is_album_image(name) || strcmp(name, image_name) == 0 ||
            (size_t) (strrchr(name, '.') - name) != stem_len) {
            continue;
        }
        if ((ignore_case ? strncasecmp(name, image_name, stem_len)
                         : strncmp(name, image_name, stem_len)) == 0) {
            out->other_image = true;
        }
    }
    closedir(dir);
    return true;
}

static bool copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    if (!in) {
        return false;
    }
    FILE *out = fopen(to, "wb");
    bool ok = out != NULL;
    char buf[1024];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0) {
        ok = fwrite(buf, 1, n, out) == n;
    }
    if (ferror(in)) {
        ok = false;
    }
    fclose(in);
    if (out && fclose(out) != 0) {
        ok = false;
    }
    if (!ok) {
        unlink(to);
    }
    return ok;
}

image_move_status_t image_routes_move(const char *image_dir, const char *relpath, const char *album,
                                      bool ignore_case, char *dest, size_t dest_size)
{
    const char *slash = strchr(relpath, '/');
    if (!http_upload_path_is_safe(relpath) || !slash || slash == relpath ||
        strchr(slash + 1, '/') || !is_album_image(slash + 1)) {
        return IMAGE_MOVE_NOT_IMAGE;
    }
    if (!album_name_is_valid(album)) {
        return IMAGE_MOVE_BAD_ALBUM;
    }
    const char *name = slash + 1;
    if ((size_t) (slash - relpath) == strlen(album) &&
        strncmp(relpath, album, slash - relpath) == 0) {
        return IMAGE_MOVE_SAME_ALBUM;
    }

    char from_dir[512], to_dir[512], from[512], to[512];
    struct stat st;
    snprintf(from_dir, sizeof(from_dir), "%s/%.*s", image_dir, (int) (slash - relpath), relpath);
    snprintf(from, sizeof(from), "%s/%s", image_dir, relpath);
    if (stat(from, &st) != 0 || !S_ISREG(st.st_mode)) {
        return IMAGE_MOVE_NO_IMAGE;
    }
    snprintf(to_dir, sizeof(to_dir), "%s/%s", image_dir, album);
    if (stat(to_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return IMAGE_MOVE_NO_ALBUM;
    }
    if (snprintf(dest, dest_size, "%s/%s", album, name) >= (int) dest_size) {
        return IMAGE_MOVE_FAILED;
    }
    snprintf(to, sizeof(to), "%s/%s", image_dir, dest);

    // An image there of the same name, in any format, would share the
    // thumbnail; rename() also replaces a file on POSIX but not on FAT
    stem_scan_t at_dest, at_source;
    if (!scan_stem(to_dir, name, ignore_case, &at_dest) ||
        !scan_stem(from_dir, name, ignore_case, &at_source)) {
        return IMAGE_MOVE_FAILED;
    }
    if (at_dest.other_image || stat(to, &st) == 0) {
        return IMAGE_MOVE_EXISTS;
    }
    if (rename(from, to) != 0) {
        ESP_LOGE(TAG, "Failed to move %s to %s", from, to);
        return IMAGE_MOVE_FAILED;
    }

    char thumb_from[sizeof(from_dir) + sizeof(at_source.thumb)];
    char thumb_to[sizeof(to_dir) + sizeof(at_source.thumb)];
    // No image there has that name: a .jpg of it is a stray, and would be
    // listed as this image's thumbnail
    if (at_dest.thumb[0]) {
        snprintf(thumb_to, sizeof(thumb_to), "%s/%s", to_dir, at_dest.thumb);
        unlink(thumb_to);
    }
    if (at_source.thumb[0]) {
        snprintf(thumb_from, sizeof(thumb_from), "%s/%s", from_dir, at_source.thumb);
        snprintf(thumb_to, sizeof(thumb_to), "%s/%s", to_dir, at_source.thumb);
        // Another image left behind still uses it
        bool ok = at_source.other_image ? copy_file(thumb_from, thumb_to)
                                        : rename(thumb_from, thumb_to) == 0;
        if (!ok) {
            ESP_LOGW(TAG, "Failed to move thumbnail %s", thumb_from);
        }
    }
    return IMAGE_MOVE_OK;
}

const char *image_routes_record_after_move(const char *record, const char *from, const char *to,
                                           bool ignore_case)
{
    if (!record || !record[0]) {
        return NULL;
    }
    return (ignore_case ? strcasecmp(record, from) : strcmp(record, from)) == 0 ? to : NULL;
}
