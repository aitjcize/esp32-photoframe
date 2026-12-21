#include "http_upload.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "album_name.h"
#include "esp_log.h"

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static const char *TAG = "http_upload";

static bool fail(http_upload_error_t *err, http_upload_status_t status, const char *message)
{
    err->status = status;
    snprintf(err->message, sizeof(err->message), "%s", message);
    return false;
}

// Removes the parts written so far; their storage filled up
static bool storage_full(http_upload_error_t *err, FILE *fp, multipart_result_t *result, char *buf)
{
    if (fp) {
        fclose(fp);
    }
    if (result->has_image) {
        unlink(result->image_path);
    }
    if (result->has_thumbnail) {
        unlink(result->thumbnail_path);
    }
    free(buf);
    return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Not enough storage for the file");
}

// The quoted value of a part header parameter (name="..."), or NULL. The
// parameter must start the headers or follow a ';' or whitespace, so "name"
// doesn't match the end of "filename" whichever order a client sends them in.
static char *find_header_param(char *headers, const char *param)
{
    size_t len = strlen(param);
    for (char *p = strstr(headers, param); p; p = strstr(p + 1, param)) {
        bool starts = p == headers || p[-1] == ';' || p[-1] == ' ' || p[-1] == '\t';
        if (starts && p[len] == '=' && p[len + 1] == '"') {
            return p + len + 2;
        }
    }
    return NULL;
}

bool http_upload_parse_multipart(http_upload_recv_fn recv, void *ctx, int content_len,
                                 const char *content_type, const char *base_dir,
                                 const char *image_filename, const char *thumb_filename,
                                 multipart_result_t *result, bool require_png,
                                 http_upload_error_t *err)
{
    err->status = HTTP_UPLOAD_OK;
    err->message[0] = '\0';
    result->has_image = false;
    result->has_thumbnail = false;

    // One byte past MULTIPART_BUF_SIZE keeps the data received NUL-terminated,
    // so the header searches below (strstr, strchr) stop at its end
    enum { MULTIPART_BUF_SIZE = 4096 };
    char *buf = malloc(MULTIPART_BUF_SIZE + 1);
    if (!buf) {
        return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Memory allocation failed");
    }
    buf[0] = '\0';

    ESP_LOGI(TAG, "Processing multipart upload, content length: %d", content_len);

    int buf_len = 0;
    int remaining = content_len;

    if (!content_type) {
        free(buf);
        return fail(err, HTTP_UPLOAD_BAD_REQUEST, "No Content-Type header");
    }

    const char *boundary_start = strstr(content_type, "boundary=");
    if (!boundary_start) {
        free(buf);
        return fail(err, HTTP_UPLOAD_BAD_REQUEST, "No boundary found");
    }

    boundary_start += 9;
    const char *boundary_end = strchr(boundary_start, '\r');
    if (!boundary_end)
        boundary_end = strchr(boundary_start, '\n');
    if (!boundary_end)
        boundary_end = strchr(boundary_start, ';');
    if (!boundary_end)
        boundary_end = boundary_start + strlen(boundary_start);

    char boundary[128];
    int boundary_value_len = boundary_end - boundary_start;
    snprintf(boundary, sizeof(boundary), "--%.*s", boundary_value_len, boundary_start);
    int full_boundary_len = strlen(boundary);

    char current_field[64] = {0};
    bool header_parsed = false;
    FILE *fp = NULL;
    int idle_timeouts = 0;

    while (remaining > 0 || buf_len > 0) {
        // Part headers are read until the buffer is full; file data a half
        // buffer at a time, keeping room for a boundary split across reads
        if (remaining > 0 && buf_len < (header_parsed ? 2048 : MULTIPART_BUF_SIZE)) {
            int to_read = MIN(remaining, MULTIPART_BUF_SIZE - buf_len);
            int received = recv(ctx, buf + buf_len, to_read);

            if (received == HTTP_UPLOAD_RECV_TIMEOUT &&
                ++idle_timeouts < UPLOAD_MAX_IDLE_TIMEOUTS) {
                continue;
            }
            if (received <= 0) {
                if (fp)
                    fclose(fp);
                if (result->has_image)
                    unlink(result->image_path);
                if (result->has_thumbnail)
                    unlink(result->thumbnail_path);
                free(buf);
                return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Failed to receive file");
            }
            idle_timeouts = 0;

            buf_len += received;
            remaining -= received;
            buf[buf_len] = '\0';
        }

        if (!header_parsed) {
            // Parse headers only once complete, or each read would reopen the
            // file and leak the handle
            char *data_start = strstr(buf, "\r\n\r\n");
            if (data_start && data_start < buf + buf_len) {
                *data_start = '\0';
                char *name_start = find_header_param(buf, "name");
                if (name_start && name_start < buf + buf_len) {
                    char *name_end = strchr(name_start, '"');
                    if (name_end && name_end < buf + buf_len) {
                        int name_len = name_end - name_start;
                        strncpy(current_field, name_start,
                                MIN(name_len, sizeof(current_field) - 1));
                        current_field[MIN(name_len, sizeof(current_field) - 1)] = '\0';
                    }
                }

                char *filename_start = find_header_param(buf, "filename");
                if (filename_start && filename_start < buf + buf_len) {
                    char *filename_end = strchr(filename_start, '"');
                    if (filename_end && filename_end < buf + buf_len) {
                        int name_len = filename_end - filename_start;

                        if (strcmp(current_field, "image") == 0) {
                            strncpy(result->original_filename, filename_start,
                                    MIN(name_len, sizeof(result->original_filename) - 1));
                            result->original_filename[MIN(
                                name_len, sizeof(result->original_filename) - 1)] = '\0';

                            if (require_png) {
                                char *ext = strrchr(result->original_filename, '.');
                                if (!ext || (strcasecmp(ext, ".png") != 0 &&
                                             strcasecmp(ext, ".epdgz") != 0)) {
                                    if (fp)
                                        fclose(fp);
                                    free(buf);
                                    return fail(err, HTTP_UPLOAD_BAD_REQUEST,
                                                "Only PNG and EPDGZ files are allowed");
                                }
                            }

                            snprintf(result->image_path, sizeof(result->image_path), "%s/%s",
                                     base_dir, image_filename);
                            fp = fopen(result->image_path, "wb");
                            if (!fp) {
                                free(buf);
                                return fail(err, HTTP_UPLOAD_INTERNAL_ERROR,
                                            "Failed to create file");
                            }
                            result->has_image = true;
                        } else if (strcmp(current_field, "thumbnail") == 0) {
                            snprintf(result->thumbnail_path, sizeof(result->thumbnail_path),
                                     "%s/%s", base_dir, thumb_filename);
                            fp = fopen(result->thumbnail_path, "wb");
                            if (!fp) {
                                free(buf);
                                return fail(err, HTTP_UPLOAD_INTERNAL_ERROR,
                                            "Failed to create file");
                            }
                            result->has_thumbnail = true;
                        }
                    }
                }

                *data_start = '\r';
                data_start += 4;
                int header_len = data_start - buf;
                header_parsed = true;
                buf_len -= header_len;
                memmove(buf, data_start, buf_len);
                buf[buf_len] = '\0';
            } else if (remaining == 0) {
                break;
            } else if (buf_len >= MULTIPART_BUF_SIZE) {
                // Part headers that fill the whole buffer can't be legitimate
                if (fp)
                    fclose(fp);
                free(buf);
                return fail(err, HTTP_UPLOAD_BAD_REQUEST, "Multipart part headers too large");
            }
        } else {
            char *boundary_pos = NULL;
            for (int i = 0; i <= buf_len - full_boundary_len; i++) {
                if (memcmp(buf + i, boundary, full_boundary_len) == 0) {
                    boundary_pos = buf + i;
                    break;
                }
            }

            if (boundary_pos) {
                // The CRLF before the boundary belongs to the delimiter, not
                // to the file (RFC 2046); the first boundary has none
                int data_len = boundary_pos - buf;
                if (data_len >= 2 && buf[data_len - 2] == '\r' && buf[data_len - 1] == '\n') {
                    data_len -= 2;
                }
                if (fp && data_len > 0 && fwrite(buf, 1, data_len, fp) != (size_t) data_len) {
                    return storage_full(err, fp, result, buf);
                }

                if (fp) {
                    // Buffered bytes only reach storage here
                    int closed = fclose(fp);
                    fp = NULL;
                    if (closed != 0) {
                        return storage_full(err, NULL, result, buf);
                    }
                }

                int consumed = (boundary_pos - buf) + full_boundary_len;
                buf_len -= consumed;
                memmove(buf, buf + consumed, buf_len);
                buf[buf_len] = '\0';  // the next part's headers are searched as text
                header_parsed = false;
                current_field[0] = '\0';
            } else {
                // Hold back what could be the start of a boundary split across
                // reads, and the CRLF that would precede it
                int safe_write = buf_len - (full_boundary_len + 1);
                if (safe_write > 0 && remaining > 0) {
                    if (fp && fwrite(buf, 1, safe_write, fp) != (size_t) safe_write) {
                        return storage_full(err, fp, result, buf);
                    }
                    buf_len -= safe_write;
                    memmove(buf, buf + safe_write, buf_len);
                    buf[buf_len] = '\0';
                } else if (remaining == 0 && buf_len > 0) {
                    if (fp && fwrite(buf, 1, buf_len, fp) != (size_t) buf_len) {
                        return storage_full(err, fp, result, buf);
                    }
                    buf_len = 0;
                }
            }
        }
    }

    if (fp && fclose(fp) != 0) {
        return storage_full(err, NULL, result, buf);
    }
    free(buf);

    return true;
}

bool http_upload_receive_raw(http_upload_recv_fn recv, void *ctx, size_t content_len,
                             const char *dest_path, http_upload_error_t *err)
{
    err->status = HTTP_UPLOAD_OK;
    err->message[0] = '\0';
    const size_t MAX_UPLOAD_SIZE = UPLOAD_MAX_RAW_SIZE;

    if (content_len == 0) {
        return fail(err, HTTP_UPLOAD_BAD_REQUEST, "Empty request body");
    }

    if (content_len > MAX_UPLOAD_SIZE) {
        ESP_LOGW(TAG, "Upload rejected: %zu bytes exceeds limit of %zu bytes", content_len,
                 MAX_UPLOAD_SIZE);
        err->status = HTTP_UPLOAD_BAD_REQUEST;
        snprintf(err->message, sizeof(err->message),
                 "File too large: %zu KB (max: %zu KB). Please compress or resize your image.",
                 content_len / 1024, MAX_UPLOAD_SIZE / 1024);
        return false;
    }

    ESP_LOGI(TAG, "Receiving image for direct display, size: %zu bytes (%.1f KB)", content_len,
             content_len / 1024.0);

    // Only the upload temp is cleared up front; the current-image files are
    // replaced on success so a failed upload can't break /api/current_image
    unlink(dest_path);

    FILE *fp = fopen(dest_path, "wb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to create temporary file");
        return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Failed to create temporary file");
    }

    char *buf = malloc(4096);
    if (!buf) {
        fclose(fp);
        return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Memory allocation failed");
    }

    size_t received = 0;
    int idle_timeouts = 0;
    while (received < content_len) {
        size_t to_read = MIN(4096, content_len - received);
        int ret = recv(ctx, buf, to_read);
        if (ret == HTTP_UPLOAD_RECV_TIMEOUT && ++idle_timeouts < UPLOAD_MAX_IDLE_TIMEOUTS) {
            continue;
        }
        idle_timeouts = 0;
        if (ret <= 0) {
            ESP_LOGE(TAG, "Failed to receive data");
            free(buf);
            fclose(fp);
            unlink(dest_path);
            return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Failed to receive data");
        }

        if (fwrite(buf, 1, ret, fp) != (size_t) ret) {
            free(buf);
            fclose(fp);
            unlink(dest_path);
            return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Not enough storage for the file");
        }
        received += ret;
    }

    free(buf);
    // Buffered bytes only reach storage here
    if (fclose(fp) != 0) {
        unlink(dest_path);
        return fail(err, HTTP_UPLOAD_INTERNAL_ERROR, "Not enough storage for the file");
    }

    ESP_LOGI(TAG, "Image received successfully");
    return true;
}

void http_upload_url_decode(char *dst, const char *src, size_t dst_size)
{
    size_t i = 0, j = 0;
    while (src[i] && j < dst_size - 1) {
        if (src[i] == '%' && isxdigit((unsigned char) src[i + 1]) &&
            isxdigit((unsigned char) src[i + 2])) {
            // An invalid or cut-short escape is kept as text
            char hex[3] = {src[i + 1], src[i + 2], '\0'};
            dst[j++] = (char) strtol(hex, NULL, 16);
            i += 3;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            i++;
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

bool http_upload_path_is_safe(const char *path)
{
    if (!path || path[0] == '/') {
        return false;
    }
    if (strstr(path, "..") != NULL) {
        return false;
    }
    return true;
}

bool http_upload_album_file_name(const char *original_filename, char *base, size_t base_size,
                                 char *ext_out, size_t ext_size)
{
    const char *ext = strrchr(original_filename, '.');
    if (ext) {
        int base_len = ext - original_filename;
        int safe_len = MIN(base_len, (int) base_size - 1);
        snprintf(base, base_size, "%.*s", safe_len, original_filename);
    } else {
        strncpy(base, original_filename, base_size - 1);
        base[base_size - 1] = '\0';
    }

    // Reject "../../x.png" and the like, which would land outside the images
    // folder
    if (strpbrk(original_filename, "/\\") != NULL || !album_name_is_valid(base)) {
        return false;
    }

    snprintf(ext_out, ext_size, "%s", (ext && strcasecmp(ext, ".epdgz") == 0) ? ".epdgz" : ".png");
    return true;
}

image_format_t http_upload_format_from_content_type(const char *content_type)
{
    if (strstr(content_type, "image/png")) {
        return IMAGE_FORMAT_PNG;
    } else if (strstr(content_type, "image/bmp")) {
        return IMAGE_FORMAT_BMP;
    } else if (strstr(content_type, "image/jpeg")) {
        return IMAGE_FORMAT_JPG;
    } else if (strstr(content_type, "application/x-epdgz")) {
        return IMAGE_FORMAT_EPD_GZ;
    }
    return IMAGE_FORMAT_UNKNOWN;
}
