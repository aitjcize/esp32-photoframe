#pragma once

#include <stdbool.h>

// Whether two URLs name the same server: scheme, host and port, compared
// without regard to case
bool url_same_server(const char *a, const char *b);
