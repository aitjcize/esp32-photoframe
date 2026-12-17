#ifndef __APPLE__
#define _GNU_SOURCE
#endif
#include "limited_file.h"

#include <errno.h>

static size_t s_capacity;
static size_t s_stored;

static long store(const char *buf, size_t len)
{
    (void) buf;
    if (s_stored >= s_capacity) {
        errno = ENOSPC;
        return -1;
    }
    size_t room = s_capacity - s_stored;
    size_t n = len < room ? len : room;
    s_stored += n;
    return (long) n;
}

#ifdef __APPLE__
static int write_fn(void *cookie, const char *buf, int len)
{
    (void) cookie;
    return (int) store(buf, (size_t) len);
}

FILE *limited_file_open(size_t capacity)
{
    s_capacity = capacity;
    s_stored = 0;
    return funopen(NULL, NULL, write_fn, NULL, NULL);
}
#else
static ssize_t write_fn(void *cookie, const char *buf, size_t len)
{
    (void) cookie;
    return (ssize_t) store(buf, len);
}

FILE *limited_file_open(size_t capacity)
{
    s_capacity = capacity;
    s_stored = 0;
    cookie_io_functions_t io = {.read = NULL, .write = write_fn, .seek = NULL, .close = NULL};
    return fopencookie(NULL, "w", io);
}
#endif

size_t limited_file_stored(void)
{
    return s_stored;
}
