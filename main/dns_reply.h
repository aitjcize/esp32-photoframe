#pragma once

#include <stddef.h>
#include <stdint.h>

// The captive portal's DNS answer: every name is this frame. Kept free of
// ESP-IDF so it is host-tested.

// Reply to the DNS query in query[0..len) in out (out_size bytes): the header
// and first question, plus an A record for ipv4 (host byte order) when the
// question asks for one. Other types get an empty answer, so a client falls
// back to A. The query's other sections (an EDNS OPT record) are left out.
// Returns the reply's length, or 0 to drop a reply, a malformed query or one
// that doesn't fit.
size_t dns_reply_build(const uint8_t *query, size_t len, uint8_t *out, size_t out_size,
                       uint32_t ipv4);
