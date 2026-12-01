#include "url_util.h"

#include <string.h>
#include <strings.h>

bool url_same_server(const char *a, const char *b)
{
    const char *a_host = strstr(a, "://");
    const char *b_host = strstr(b, "://");
    if (!a_host || !b_host) {
        return false;
    }
    size_t a_len = (size_t) (a_host - a) + 3 + strcspn(a_host + 3, "/?#");
    size_t b_len = (size_t) (b_host - b) + 3 + strcspn(b_host + 3, "/?#");
    return a_len == b_len && strncasecmp(a, b, a_len) == 0;
}
