#include "dns_reply.h"

#include <string.h>

#define DNS_HEADER_LEN 12
#define DNS_TYPE_A 1
#define DNS_CLASS_IN 1
#define DNS_ANSWER_LEN 16

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t) ((p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) (v >> 8);
    p[1] = (uint8_t) v;
}

size_t dns_reply_build(const uint8_t *query, size_t len, uint8_t *out, size_t out_size,
                       uint32_t ipv4)
{
    if (len < DNS_HEADER_LEN || (query[2] & 0x80) || get16(query + 4) == 0) {
        return 0;  // too short, a reply, or no question
    }

    // The first question's name: labels up to the root, no compression
    size_t pos = DNS_HEADER_LEN;
    while (pos < len && query[pos] != 0) {
        if (query[pos] > 63) {
            return 0;
        }
        pos += 1 + query[pos];
    }
    size_t question_end = pos + 1 + 4;  // root label, type, class
    if (question_end > len) {
        return 0;
    }
    uint16_t type = get16(query + pos + 1);
    uint16_t class = get16(query + pos + 3);
    int answers = (type == DNS_TYPE_A && class == DNS_CLASS_IN) ? 1 : 0;

    size_t reply_len = question_end + answers * DNS_ANSWER_LEN;
    if (reply_len > out_size) {
        return 0;
    }
    memcpy(out, query, question_end);
    out[2] = 0x80 | (query[2] & 0x01);  // response, recursion desired as asked
    out[3] = 0x80;                      // recursion available, no error
    put16(out + 4, 1);
    put16(out + 6, (uint16_t) answers);
    put16(out + 8, 0);
    put16(out + 10, 0);

    if (answers) {
        uint8_t *a = out + question_end;
        put16(a, 0xC000 | DNS_HEADER_LEN);  // the question's name
        put16(a + 2, DNS_TYPE_A);
        put16(a + 4, DNS_CLASS_IN);
        put16(a + 6, 0);  // TTL: 60 s
        put16(a + 8, 60);
        put16(a + 10, 4);
        a[12] = (uint8_t) (ipv4 >> 24);
        a[13] = (uint8_t) (ipv4 >> 16);
        a[14] = (uint8_t) (ipv4 >> 8);
        a[15] = (uint8_t) ipv4;
    }
    return reply_len;
}
