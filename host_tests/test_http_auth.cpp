#include <gtest/gtest.h>

extern "C" {
#include "http_auth.h"
}

#include <array>
#include <string>

// base64("user:secret") etc. -- spelled out so the tests read as wire data.
static std::string basic(const std::string &user, const std::string &pass)
{
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string in = user + ":" + pass, out;
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned v = (unsigned char) in[i] << 16;
        size_t n = 1;
        if (i + 1 < in.size()) {
            v |= (unsigned char) in[i + 1] << 8;
            n++;
        }
        if (i + 2 < in.size()) {
            v |= (unsigned char) in[i + 2];
            n++;
        }
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += (n > 1) ? tbl[(v >> 6) & 63] : '=';
        out += (n > 2) ? tbl[v & 63] : '=';
    }
    return "Basic " + out;
}

// An unset password means the feature is off -- every request must pass, with
// or without an Authorization header. This is the default state.
TEST(HttpAuth, DisabledWhenNoPasswordConfigured)
{
    EXPECT_TRUE(http_auth_header_matches(nullptr, ""));
    EXPECT_TRUE(http_auth_header_matches(nullptr, nullptr));
    EXPECT_TRUE(http_auth_header_matches(basic("u", "anything").c_str(), ""));
}

TEST(HttpAuth, AcceptsCorrectPassword)
{
    EXPECT_TRUE(http_auth_header_matches(basic("admin", "hunter2").c_str(), "hunter2"));
}

// The username half is not part of the secret.
TEST(HttpAuth, IgnoresUsername)
{
    EXPECT_TRUE(http_auth_header_matches(basic("", "hunter2").c_str(), "hunter2"));
    EXPECT_TRUE(http_auth_header_matches(basic("somebody-else", "hunter2").c_str(), "hunter2"));
}

TEST(HttpAuth, RejectsWrongPassword)
{
    EXPECT_FALSE(http_auth_header_matches(basic("admin", "hunter3").c_str(), "hunter2"));
    EXPECT_FALSE(http_auth_header_matches(basic("admin", "").c_str(), "hunter2"));
}

// A correct prefix must not be accepted -- the comparison is length-aware.
TEST(HttpAuth, RejectsPrefixOfThePassword)
{
    EXPECT_FALSE(http_auth_header_matches(basic("admin", "hunter").c_str(), "hunter2"));
    EXPECT_FALSE(http_auth_header_matches(basic("admin", "hunter22").c_str(), "hunter2"));
}

TEST(HttpAuth, RequiresBasicScheme)
{
    EXPECT_FALSE(http_auth_header_matches("Bearer hunter2", "hunter2"));
    EXPECT_FALSE(http_auth_header_matches("hunter2", "hunter2"));
    EXPECT_FALSE(http_auth_header_matches(nullptr, "hunter2"));
    EXPECT_FALSE(http_auth_header_matches("", "hunter2"));
}

// Scheme token is case-insensitive per RFC 7235.
TEST(HttpAuth, SchemeIsCaseInsensitive)
{
    std::string h = basic("admin", "hunter2");
    h[0] = 'b';
    EXPECT_TRUE(http_auth_header_matches(h.c_str(), "hunter2"));
}

// A password may contain ':' -- only the first separator splits the credential.
TEST(HttpAuth, PasswordMayContainColon)
{
    EXPECT_TRUE(http_auth_header_matches(basic("admin", "a:b:c").c_str(), "a:b:c"));
}

TEST(HttpAuth, RejectsMalformedBase64)
{
    EXPECT_FALSE(http_auth_header_matches("Basic !!!!not-base64!!!!", "hunter2"));
    EXPECT_FALSE(http_auth_header_matches("Basic ", "hunter2"));
}

// No ':' at all is not a credential, even if the text equals the password.
TEST(HttpAuth, RejectsCredentialWithoutSeparator)
{
    EXPECT_FALSE(http_auth_header_matches("Basic aHVudGVyMg==", "hunter2"));  // "hunter2"
}

// An over-long credential must be refused rather than truncated into a match.
TEST(HttpAuth, RejectsOverlongCredential)
{
    EXPECT_FALSE(
        http_auth_header_matches(basic(std::string(400, 'u'), "hunter2").c_str(), "hunter2"));
}

// ---------------------------------------------------------------------------
// Brute-force limiter

class HttpAuthLimiter : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        http_auth_limiter_reset();
    }

    static std::array<uint8_t, HTTP_AUTH_ADDR_LEN> ip(uint8_t last)
    {
        std::array<uint8_t, HTTP_AUTH_ADDR_LEN> a{};
        a[10] = 0xff;
        a[11] = 0xff;
        a[12] = 192;
        a[13] = 168;
        a[15] = last;
        return a;
    }

    static void fail(const std::array<uint8_t, HTTP_AUTH_ADDR_LEN> &a, int n, int64_t now)
    {
        for (int i = 0; i < n; i++) {
            http_auth_limiter_record(a.data(), false, now);
        }
    }
};

// A typo or two must never lock the owner out.
TEST_F(HttpAuthLimiter, FreeFailuresDoNotLockOut)
{
    auto a = ip(10);
    fail(a, HTTP_AUTH_FREE_FAILURES, 1000);
    EXPECT_TRUE(http_auth_limiter_allowed(a.data(), 1000, nullptr));
}

TEST_F(HttpAuthLimiter, LocksOutAfterFreeFailuresThenExpires)
{
    auto a = ip(10);
    fail(a, HTTP_AUTH_FREE_FAILURES + 1, 1000);

    int64_t retry = 0;
    EXPECT_FALSE(http_auth_limiter_allowed(a.data(), 1000, &retry));
    EXPECT_EQ(retry, HTTP_AUTH_LOCKOUT_BASE_MS);
    EXPECT_FALSE(
        http_auth_limiter_allowed(a.data(), 1000 + HTTP_AUTH_LOCKOUT_BASE_MS - 1, nullptr));
    EXPECT_TRUE(http_auth_limiter_allowed(a.data(), 1000 + HTTP_AUTH_LOCKOUT_BASE_MS, nullptr));
}

TEST_F(HttpAuthLimiter, LockoutDoublesAndIsCapped)
{
    auto a = ip(10);
    fail(a, HTTP_AUTH_FREE_FAILURES + 2, 0);  // second failure past the free ones
    int64_t retry = 0;
    EXPECT_FALSE(http_auth_limiter_allowed(a.data(), 0, &retry));
    EXPECT_EQ(retry, 2 * HTTP_AUTH_LOCKOUT_BASE_MS);

    fail(a, 100, 0);
    EXPECT_FALSE(http_auth_limiter_allowed(a.data(), 0, &retry));
    EXPECT_EQ(retry, HTTP_AUTH_LOCKOUT_MAX_MS);
}

TEST_F(HttpAuthLimiter, SuccessClearsTheRecord)
{
    auto a = ip(10);
    fail(a, HTTP_AUTH_FREE_FAILURES, 0);
    http_auth_limiter_record(a.data(), true, 0);
    fail(a, HTTP_AUTH_FREE_FAILURES, 0);  // a fresh set of free failures
    EXPECT_TRUE(http_auth_limiter_allowed(a.data(), 0, nullptr));
}

// One client guessing must not lock out another.
TEST_F(HttpAuthLimiter, ClientsAreTrackedSeparately)
{
    auto attacker = ip(66), owner = ip(10);
    fail(attacker, HTTP_AUTH_FREE_FAILURES + 1, 0);
    EXPECT_FALSE(http_auth_limiter_allowed(attacker.data(), 0, nullptr));
    EXPECT_TRUE(http_auth_limiter_allowed(owner.data(), 0, nullptr));
}

// A full table forgets the client seen least recently that isn't locked out:
// rotating addresses must not free a locked one. `quiet` is locked and never
// seen again, so the old rule would have evicted it first.
TEST_F(HttpAuthLimiter, LockedClientsAreNeverEvicted)
{
    auto quiet = ip(1);
    fail(quiet, HTTP_AUTH_FREE_FAILURES + 1, 0);
    for (uint8_t i = 2; i < 60; i++) {
        auto newcomer = ip(i);
        http_auth_limiter_record(newcomer.data(), false, i);
    }
    int64_t retry = 0;
    EXPECT_FALSE(http_auth_limiter_allowed(quiet.data(), 100, &retry));
    EXPECT_EQ(retry, HTTP_AUTH_LOCKOUT_BASE_MS - 100);  // its own lockout, still running
}

// Each new address gets its free failures, so guessing from many addresses is
// held by the budget shared by all of them.
TEST_F(HttpAuthLimiter, RotatingAddressesHitTheGlobalBudget)
{
    for (uint8_t i = 1; i <= HTTP_AUTH_GLOBAL_FREE_FAILURES; i++) {
        auto a = ip(i);
        http_auth_limiter_record(a.data(), false, i);
    }
    auto next = ip(100);
    EXPECT_TRUE(http_auth_limiter_allowed(next.data(), 50, nullptr));

    http_auth_limiter_record(next.data(), false, 50);  // one past the budget
    auto unseen = ip(101);
    int64_t retry = 0;
    EXPECT_FALSE(http_auth_limiter_allowed(unseen.data(), 50, &retry));
    EXPECT_EQ(retry, HTTP_AUTH_LOCKOUT_BASE_MS);
    EXPECT_TRUE(http_auth_limiter_allowed(unseen.data(), 50 + HTTP_AUTH_LOCKOUT_BASE_MS, nullptr));

    // Each further failure doubles it, as for one client
    http_auth_limiter_record(unseen.data(), false, 60);
    EXPECT_FALSE(http_auth_limiter_allowed(ip(102).data(), 60, &retry));
    EXPECT_EQ(retry, 2 * HTTP_AUTH_LOCKOUT_BASE_MS);
}

// The owner's clients, which signed in recently, keep working through an
// attack that has locked everyone else out; their own limit still applies.
TEST_F(HttpAuthLimiter, RecentlySignedInClientsSkipTheGlobalLockout)
{
    auto owner = ip(10);
    http_auth_limiter_record(owner.data(), true, 0);
    for (uint8_t i = 100; i < 100 + HTTP_AUTH_GLOBAL_FREE_FAILURES + 1; i++) {
        http_auth_limiter_record(ip(i).data(), false, 1);
    }
    EXPECT_FALSE(http_auth_limiter_allowed(ip(200).data(), 2, nullptr));
    EXPECT_TRUE(http_auth_limiter_allowed(owner.data(), 2, nullptr));

    fail(owner, HTTP_AUTH_FREE_FAILURES + 1, 3);
    EXPECT_FALSE(http_auth_limiter_allowed(owner.data(), 3, nullptr));

    // Trust lapses a day after the last sign-in
    auto phone = ip(11);
    http_auth_limiter_record(phone.data(), true, 4);
    for (uint8_t i = 150; i < 150 + HTTP_AUTH_GLOBAL_FREE_FAILURES + 1; i++) {
        http_auth_limiter_record(ip(i).data(), false, HTTP_AUTH_TRUSTED_MS + 4);
    }
    EXPECT_FALSE(http_auth_limiter_allowed(phone.data(), HTTP_AUTH_TRUSTED_MS + 4, nullptr));
}

// The budget is per window: wrong passwords spread over time never add up.
TEST_F(HttpAuthLimiter, GlobalBudgetStartsOverEachWindow)
{
    for (uint8_t i = 1; i <= HTTP_AUTH_GLOBAL_FREE_FAILURES; i++) {
        http_auth_limiter_record(ip(i).data(), false, 0);
    }
    http_auth_limiter_record(ip(50).data(), false, HTTP_AUTH_GLOBAL_WINDOW_MS);
    EXPECT_TRUE(http_auth_limiter_allowed(ip(51).data(), HTTP_AUTH_GLOBAL_WINDOW_MS, nullptr));
}
