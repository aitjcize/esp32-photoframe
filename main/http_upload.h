#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "image_processor.h"

// Request-body handling for the upload endpoints, kept free of the HTTP
// server so it is host-tested: http_server.c supplies the socket reads and
// sends the error response these leave in an http_upload_error_t.

// Receive timeouts in a row (each the server's recv_wait_timeout, 5 s) an
// upload may sit through before it is abandoned: a client that stops sending
// would otherwise hold the HTTP server's only worker indefinitely
#define UPLOAD_MAX_IDLE_TIMEOUTS 6

// Largest raw (non-multipart) body accepted for direct display
#define UPLOAD_MAX_RAW_SIZE (5 * 1024 * 1024)

// What an http_upload_recv_fn returns for a read that timed out with no data
// (httpd's HTTPD_SOCK_ERR_TIMEOUT); any other value <= 0 is a failed read
#define HTTP_UPLOAD_RECV_TIMEOUT (-3)

// Read up to len bytes of the request body into buf
typedef int (*http_upload_recv_fn)(void *ctx, char *buf, size_t len);

typedef enum {
    HTTP_UPLOAD_OK = 0,
    HTTP_UPLOAD_BAD_REQUEST,     // answer 400
    HTTP_UPLOAD_INTERNAL_ERROR,  // answer 500
} http_upload_status_t;

typedef struct {
    http_upload_status_t status;
    char message[128];
} http_upload_error_t;

typedef struct {
    char image_path[512];
    char thumbnail_path[512];
    char original_filename[256];  // Original filename from upload
    bool has_image;
    bool has_thumbnail;
} multipart_result_t;

// Parse a multipart/form-data body of content_len bytes, writing the "image"
// part to base_dir/image_filename and the "thumbnail" part to
// base_dir/thumb_filename. content_type is the request's Content-Type, NULL
// when it had none. With require_png, an image whose name doesn't end in
// .png or .epdgz is refused. On failure the files written so far are removed
// only when the body stopped arriving.
bool http_upload_parse_multipart(http_upload_recv_fn recv, void *ctx, int content_len,
                                 const char *content_type, const char *base_dir,
                                 const char *image_filename, const char *thumb_filename,
                                 multipart_result_t *result, bool require_png,
                                 http_upload_error_t *err);

// Receive a raw request body of content_len bytes into dest_path, replacing
// it; removed again if the body stops arriving
bool http_upload_receive_raw(http_upload_recv_fn recv, void *ctx, size_t content_len,
                             const char *dest_path, http_upload_error_t *err);

// Decode %XX escapes and '+' (a space in query strings) into dst
void http_upload_url_decode(char *dst, const char *src, size_t dst_size);

// Whether a client-supplied path stays below the directory it is joined to:
// not absolute and no ".." anywhere
bool http_upload_path_is_safe(const char *path);

// The album file names for an uploaded image: base gets the original name
// without its extension, ext ".epdgz" for an .epdgz upload and ".png" for
// anything else. False for a name that isn't one plain file name.
bool http_upload_album_file_name(const char *original_filename, char *base, size_t base_size,
                                 char *ext, size_t ext_size);

// The image formats the frame takes, as an Accept header: sent with image
// fetches unless the schedule's header names its own, and reported as
// image_accept in /api/system-info for pushes
#define FRAME_IMAGE_ACCEPT "application/x-epdgz, image/png;q=0.9, image/jpeg;q=0.8, image/bmp;q=0.5"

// The image format a raw upload's Content-Type names; IMAGE_FORMAT_UNKNOWN
// leaves it to the file's magic bytes
image_format_t http_upload_format_from_content_type(const char *content_type);
