// Reconnect policy for the station link: only an AP that keeps rejecting the
// credentials fails a connect. An absent one runs out of attempts in a
// bounded connect and is retried forever in an unbounded one, and never
// counts against the credentials.

#include <gtest/gtest.h>

#include <cstring>
#include <string>

extern "C" {
#include "esp_wifi_types.h"
#include "wifi_retry_policy.h"
}

namespace
{

constexpr int8_t kGoodRssi = -60;
constexpr int8_t kWeakRssi = -85;
constexpr int8_t kUnknownRssi = 0;

wifi_retry_state_t fresh(bool unbounded = false)
{
    wifi_retry_state_t st = {};
    wifi_retry_reset(&st);
    if (unbounded) {
        wifi_retry_set_unbounded(&st);
    }
    return st;
}

// Feed `n` identical disconnects and return the last verdict.
wifi_retry_verdict_t feed(wifi_retry_state_t *st, uint8_t reason, int8_t rssi, int n)
{
    wifi_retry_verdict_t v = WIFI_RETRY_RECONNECT;
    for (int i = 0; i < n; i++) {
        v = wifi_retry_on_disconnect(st, reason, rssi);
    }
    return v;
}

TEST(WifiRetry, ClassifiesOnlyCredentialRejections)
{
    EXPECT_TRUE(wifi_retry_is_auth_rejection(WIFI_REASON_AUTH_FAIL, kGoodRssi));
    EXPECT_TRUE(wifi_retry_is_auth_rejection(WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kGoodRssi));
    EXPECT_TRUE(wifi_retry_is_auth_rejection(WIFI_REASON_HANDSHAKE_TIMEOUT, kGoodRssi));

    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_NO_AP_FOUND, kGoodRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_BEACON_TIMEOUT, kGoodRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_ASSOC_LEAVE, kGoodRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_AUTH_EXPIRE, kGoodRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_ASSOC_FAIL, kGoodRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_CONNECTION_FAIL, kGoodRssi));
}

// A handshake can time out because the EAPOL frames were lost, not because
// the password was wrong; on a weak link it is not held against the
// credentials. AUTH_FAIL is a verdict from the AP and always counts.
TEST(WifiRetry, HandshakeTimeoutOnWeakLinkIsNotARejection)
{
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kWeakRssi));
    EXPECT_FALSE(wifi_retry_is_auth_rejection(WIFI_REASON_HANDSHAKE_TIMEOUT, kWeakRssi));
    EXPECT_TRUE(
        wifi_retry_is_auth_rejection(WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, WIFI_WEAK_LINK_RSSI));
    EXPECT_TRUE(wifi_retry_is_auth_rejection(WIFI_REASON_AUTH_FAIL, kWeakRssi));
    // No RSSI reported: no reason to doubt the rejection.
    EXPECT_TRUE(wifi_retry_is_auth_rejection(WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kUnknownRssi));
}

// The bug: an AP that is absent (router still booting after the power cut
// that rebooted the frame) exhausts the attempts in seconds. That must never
// read as a credential failure.
TEST(WifiRetry, AbsentApRunsOutOfAttemptsWithoutRejecting)
{
    wifi_retry_state_t st = fresh();
    for (int i = 0; i < WIFI_MAX_RETRY; i++) {
        EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi),
                  WIFI_RETRY_RECONNECT)
            << "attempt " << i;
    }
    EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi),
              WIFI_RETRY_UNREACHABLE);
    EXPECT_EQ(st.verdict, WIFI_RETRY_UNREACHABLE);
    EXPECT_EQ(st.auth_rejects, 0);
}

TEST(WifiRetry, UnboundedRetriesAnAbsentApForever)
{
    wifi_retry_state_t st = fresh(true);
    EXPECT_EQ(feed(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 1000), WIFI_RETRY_RECONNECT);
    EXPECT_EQ(feed(&st, WIFI_REASON_BEACON_TIMEOUT, kGoodRssi, 1000), WIFI_RETRY_RECONNECT);
}

TEST(WifiRetry, WrongPasswordIsRejectedAfterMaxRetryInBothModes)
{
    for (bool unbounded : {false, true}) {
        wifi_retry_state_t st = fresh(unbounded);
        EXPECT_EQ(feed(&st, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kGoodRssi, WIFI_MAX_RETRY),
                  WIFI_RETRY_RECONNECT)
            << "unbounded " << unbounded;
        EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kGoodRssi),
                  WIFI_RETRY_REJECTED)
            << "unbounded " << unbounded;
    }
}

// Only an unbroken run of rejections counts: a failure after reaching an AP
// starts the count over.
TEST(WifiRetry, RejectionsMustBeConsecutive)
{
    wifi_retry_state_t st = fresh(true);
    for (int round = 0; round < 10; round++) {
        EXPECT_EQ(feed(&st, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kGoodRssi, WIFI_MAX_RETRY),
                  WIFI_RETRY_RECONNECT);
        EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_ASSOC_FAIL, kGoodRssi),
                  WIFI_RETRY_RECONNECT);
    }
    EXPECT_EQ(st.auth_rejects, 0);
}

TEST(WifiRetry, ClassifiesAttemptsThatReachedNoAp)
{
    EXPECT_TRUE(wifi_retry_reached_no_ap(WIFI_REASON_NO_AP_FOUND));
    EXPECT_TRUE(wifi_retry_reached_no_ap(WIFI_REASON_CONNECTION_FAIL));
    EXPECT_TRUE(wifi_retry_reached_no_ap(WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD));
    EXPECT_FALSE(wifi_retry_reached_no_ap(WIFI_REASON_AUTH_FAIL));
    EXPECT_FALSE(wifi_retry_reached_no_ap(WIFI_REASON_ASSOC_FAIL));
    EXPECT_FALSE(wifi_retry_reached_no_ap(WIFI_REASON_BEACON_TIMEOUT));
}

// Seen on a two-AP mesh with a wrong password: the attempts alternate between
// the APs' AUTH_FAIL and a CONNECTION_FAIL that reached neither. The
// CONNECTION_FAILs must not break the run, and a bounded connect that runs out
// of attempts reports the rejection rather than an unreachable AP.
TEST(WifiRetry, MeshRejectionsInterleavedWithNoApAreRejected)
{
    const uint8_t pattern[] = {WIFI_REASON_AUTH_FAIL, WIFI_REASON_AUTH_FAIL,
                               WIFI_REASON_CONNECTION_FAIL};
    wifi_retry_state_t st = fresh();
    wifi_retry_verdict_t v = WIFI_RETRY_RECONNECT;
    int i = 0;
    for (; v == WIFI_RETRY_RECONNECT && i < 100; i++) {
        v = wifi_retry_on_disconnect(&st, pattern[i % 3], kGoodRssi);
    }
    EXPECT_EQ(v, WIFI_RETRY_REJECTED);
    EXPECT_EQ(i, WIFI_MAX_RETRY + 1);

    wifi_retry_state_t bg = fresh(true);
    v = WIFI_RETRY_RECONNECT;
    for (i = 0; v == WIFI_RETRY_RECONNECT && i < 100; i++) {
        v = wifi_retry_on_disconnect(&bg, pattern[i % 3], kGoodRssi);
    }
    EXPECT_EQ(v, WIFI_RETRY_REJECTED);
}

// Too few rejections among the attempts: the AP may just be flaky.
TEST(WifiRetry, FewRejectionsInABoundedConnectEndUnreachable)
{
    wifi_retry_state_t st = fresh();
    feed(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, WIFI_MAX_RETRY + 1 - (WIFI_MIN_REJECTS - 1));
    EXPECT_EQ(st.verdict, WIFI_RETRY_RECONNECT);
    EXPECT_EQ(feed(&st, WIFI_REASON_AUTH_FAIL, kGoodRssi, WIFI_MIN_REJECTS - 1),
              WIFI_RETRY_UNREACHABLE);
}

// A bounded connect on a weak link: handshake timeouts count as attempts,
// not as rejections, so it ends as unreachable (ESP_ERR_TIMEOUT: credentials
// kept) rather than rejected.
TEST(WifiRetry, WeakLinkHandshakeTimeoutsEndUnreachableNotRejected)
{
    wifi_retry_state_t st = fresh();
    EXPECT_EQ(feed(&st, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kWeakRssi, WIFI_MAX_RETRY + 1),
              WIFI_RETRY_UNREACHABLE);

    wifi_retry_state_t bg = fresh(true);
    EXPECT_EQ(feed(&bg, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kWeakRssi, 100), WIFI_RETRY_RECONNECT);
}

TEST(WifiRetry, AssociationResetsBothCounts)
{
    wifi_retry_state_t st = fresh();
    feed(&st, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, kGoodRssi, WIFI_MAX_RETRY);
    EXPECT_EQ(st.attempts, WIFI_MAX_RETRY);
    EXPECT_EQ(st.auth_rejects, WIFI_MAX_RETRY);

    wifi_retry_on_connected(&st);
    EXPECT_EQ(st.attempts, 0);
    EXPECT_EQ(st.auth_rejects, 0);
    EXPECT_EQ(feed(&st, WIFI_REASON_BEACON_TIMEOUT, kGoodRssi, WIFI_MAX_RETRY),
              WIFI_RETRY_RECONNECT);
}

TEST(WifiRetry, StopEndsReconnects)
{
    wifi_retry_state_t st = fresh(true);
    wifi_retry_stop(&st);
    EXPECT_EQ(st.verdict, WIFI_RETRY_STOPPED);
    EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_ASSOC_LEAVE, kGoodRssi),
              WIFI_RETRY_STOPPED);
    EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi),
              WIFI_RETRY_STOPPED);

    // The next connect starts over.
    wifi_retry_reset(&st);
    EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi),
              WIFI_RETRY_RECONNECT);
}

// Lifting the limit while the handler is still retrying changes nothing;
// after it stopped as unreachable the caller has to start a new attempt.
TEST(WifiRetry, SetUnboundedRestartsOnlyAfterUnreachable)
{
    wifi_retry_state_t running = fresh();
    feed(&running, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 2);
    EXPECT_FALSE(wifi_retry_set_unbounded(&running));
    EXPECT_EQ(feed(&running, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 100), WIFI_RETRY_RECONNECT);

    wifi_retry_state_t exhausted = fresh();
    feed(&exhausted, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, WIFI_MAX_RETRY + 1);
    EXPECT_EQ(exhausted.verdict, WIFI_RETRY_UNREACHABLE);
    EXPECT_TRUE(wifi_retry_set_unbounded(&exhausted));
    EXPECT_EQ(exhausted.verdict, WIFI_RETRY_RECONNECT);
    EXPECT_FALSE(wifi_retry_set_unbounded(&exhausted));
    EXPECT_EQ(feed(&exhausted, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 100), WIFI_RETRY_RECONNECT);

    // A rejection verdict is final for this attempt: nothing to restart.
    wifi_retry_state_t rejected = fresh();
    feed(&rejected, WIFI_REASON_AUTH_FAIL, kGoodRssi, WIFI_MAX_RETRY + 1);
    EXPECT_EQ(rejected.verdict, WIFI_RETRY_REJECTED);
    EXPECT_FALSE(wifi_retry_set_unbounded(&rejected));
}

// Rejected credentials are tried again later, never given up: the counts start
// over, and the AP has to reject them WIFI_MAX_RETRY + 1 times again.
TEST(WifiRetry, ResumeStartsOverOnlyAfterRejected)
{
    for (bool unbounded : {false, true}) {
        wifi_retry_state_t st = fresh(unbounded);
        feed(&st, WIFI_REASON_AUTH_FAIL, kGoodRssi, WIFI_MAX_RETRY + 1);
        ASSERT_EQ(st.verdict, WIFI_RETRY_REJECTED);
        EXPECT_TRUE(wifi_retry_resume(&st));
        EXPECT_EQ(st.verdict, WIFI_RETRY_RECONNECT);
        EXPECT_EQ(feed(&st, WIFI_REASON_AUTH_FAIL, kGoodRssi, WIFI_MAX_RETRY),
                  WIFI_RETRY_RECONNECT);
        EXPECT_EQ(wifi_retry_on_disconnect(&st, WIFI_REASON_AUTH_FAIL, kGoodRssi),
                  WIFI_RETRY_REJECTED);
        EXPECT_EQ(st.unbounded, unbounded);
    }

    // Nothing to resume otherwise: still trying, unreachable, connected or stopped
    wifi_retry_state_t trying = fresh();
    EXPECT_FALSE(wifi_retry_resume(&trying));
    wifi_retry_state_t unreachable = fresh();
    feed(&unreachable, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, WIFI_MAX_RETRY + 1);
    EXPECT_FALSE(wifi_retry_resume(&unreachable));
    EXPECT_EQ(unreachable.verdict, WIFI_RETRY_UNREACHABLE);
    wifi_retry_state_t stopped = fresh();
    feed(&stopped, WIFI_REASON_AUTH_FAIL, kGoodRssi, WIFI_MAX_RETRY + 1);
    wifi_retry_stop(&stopped);
    EXPECT_FALSE(wifi_retry_resume(&stopped));
    EXPECT_EQ(stopped.verdict, WIFI_RETRY_STOPPED);
}

// A connect started later in the same session (credentials changed from the
// web UI) keeps the unbounded mode an interactive boot chose.
TEST(WifiRetry, ResetKeepsUnboundedMode)
{
    wifi_retry_state_t st = fresh(true);
    feed(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 50);
    wifi_retry_reset(&st);
    EXPECT_EQ(st.attempts, 0);
    EXPECT_EQ(feed(&st, WIFI_REASON_NO_AP_FOUND, kUnknownRssi, 50), WIFI_RETRY_RECONNECT);
}

}  // namespace

// wifi_manager_connect's check of the CONNECTED bit: a GOT_IP left over from
// the link before the connect must not pass for the new network (specs/wifi)
TEST(WifiRetry, JoinedOnlyWhenAssociatedWithTheRequestedNetwork)
{
    uint8_t home[33] = "home";
    EXPECT_TRUE(wifi_retry_joined(true, home, "home"));
    EXPECT_FALSE(wifi_retry_joined(false, home, "home"));
    EXPECT_FALSE(wifi_retry_joined(true, home, "new"));
    EXPECT_FALSE(wifi_retry_joined(true, home, "home2"));

    // A 32-byte SSID fills the field with no terminator
    uint8_t full[33];
    memset(full, 'a', 32);
    full[32] = 'x';
    EXPECT_TRUE(wifi_retry_joined(true, full, std::string(32, 'a').c_str()));
}
