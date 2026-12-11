// dns_reply.c: the captive portal's DNS answers (every name is the frame)

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

extern "C" {
#include "dns_reply.h"
}

namespace
{

const uint32_t FRAME_IP = 0xC0A80401;  // 192.168.4.1

// A query for name with the given type, optionally with an EDNS OPT record
std::vector<uint8_t> Query(const std::string &name, uint16_t type, bool edns = false)
{
    std::vector<uint8_t> q = {0x12, 0x34, 0x01, 0x00, 0, 1,
                              0,    0,    0,    0,    0, (uint8_t) (edns ? 1 : 0)};
    size_t start = 0;
    while (start <= name.size()) {
        size_t dot = name.find('.', start);
        if (dot == std::string::npos)
            dot = name.size();
        q.push_back((uint8_t) (dot - start));
        q.insert(q.end(), name.begin() + start, name.begin() + dot);
        start = dot + 1;
    }
    q.push_back(0);
    q.insert(q.end(), {(uint8_t) (type >> 8), (uint8_t) type, 0, 1});
    if (edns) {
        // root name, type OPT (41), UDP size 1232, no extended flags or data
        q.insert(q.end(), {0, 0, 41, 0x04, 0xD0, 0, 0, 0, 0, 0, 0});
    }
    return q;
}

std::vector<uint8_t> Reply(const std::vector<uint8_t> &query, size_t out_size = 512)
{
    std::vector<uint8_t> out(out_size);
    size_t n = dns_reply_build(query.data(), query.size(), out.data(), out.size(), FRAME_IP);
    out.resize(n);
    return out;
}

uint16_t U16(const std::vector<uint8_t> &r, size_t at)
{
    return (uint16_t) ((r[at] << 8) | r[at + 1]);
}

TEST(DnsReplyTest, AnswersAnAQueryWithTheFrame)
{
    auto query = Query("captive.apple.com", 1);
    auto r = Reply(query);
    ASSERT_EQ(r.size(), query.size() + 16);
    EXPECT_EQ(U16(r, 0), 0x1234);          // same id
    EXPECT_EQ(r[2] & 0x80, 0x80);          // a response
    EXPECT_EQ(r[2] & 0x01, 0x01);          // recursion desired, as asked
    EXPECT_EQ(r[3] & 0x0F, 0);             // no error
    EXPECT_EQ(U16(r, 4), 1);               // one question
    EXPECT_EQ(U16(r, 6), 1);               // one answer
    EXPECT_EQ(U16(r, 8) + U16(r, 10), 0);  // nothing else
    const size_t a = query.size();
    EXPECT_EQ(U16(r, a), 0xC00C);  // the question's name
    EXPECT_EQ(U16(r, a + 2), 1);   // A
    EXPECT_EQ(U16(r, a + 10), 4);
    EXPECT_EQ(std::vector<uint8_t>(r.end() - 4, r.end()), (std::vector<uint8_t>{192, 168, 4, 1}));
}

// The OPT record a resolver adds is not echoed: before, the answer landed
// after it and the reply was malformed
TEST(DnsReplyTest, LeavesAnEdnsRecordOut)
{
    auto plain = Reply(Query("example.com", 1));
    auto edns = Reply(Query("example.com", 1, true));
    EXPECT_EQ(edns, plain);
    EXPECT_EQ(U16(edns, 10), 0);
}

// No AAAA record to give: an empty answer makes the client use the A one
TEST(DnsReplyTest, OtherTypesGetAnEmptyAnswer)
{
    auto query = Query("example.com", 28);
    auto r = Reply(query);
    ASSERT_EQ(r.size(), query.size());
    EXPECT_EQ(U16(r, 6), 0);
    EXPECT_EQ(r[3] & 0x0F, 0);
}

TEST(DnsReplyTest, DropsWhatIsNotAQuery)
{
    auto reply = Query("example.com", 1);
    reply[2] |= 0x80;
    EXPECT_TRUE(Reply(reply).empty());

    auto no_question = Query("example.com", 1);
    no_question[5] = 0;
    EXPECT_TRUE(Reply(no_question).empty());

    EXPECT_TRUE(Reply(std::vector<uint8_t>(11, 0)).empty());
}

TEST(DnsReplyTest, DropsAMalformedName)
{
    auto truncated = Query("example.com", 1);
    truncated.resize(truncated.size() - 3);  // type and class cut short
    EXPECT_TRUE(Reply(truncated).empty());

    auto unterminated = Query("example.com", 1);
    unterminated.resize(20);  // the name runs off the end
    EXPECT_TRUE(Reply(unterminated).empty());

    auto pointer = Query("example.com", 1);
    pointer[12] = 0xC0;  // a compression pointer has no place in a question
    EXPECT_TRUE(Reply(pointer).empty());
}

TEST(DnsReplyTest, DropsAReplyThatDoesNotFit)
{
    auto query = Query("example.com", 1);
    EXPECT_TRUE(Reply(query, query.size() + 15).empty());
    EXPECT_EQ(Reply(query, query.size() + 16).size(), query.size() + 16);
}

}  // namespace
