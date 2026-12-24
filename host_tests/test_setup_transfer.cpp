#include <gtest/gtest.h>

#include <cstring>

extern "C" {
#include "setup_commands.h"
#include "setup_transfer.h"
}

namespace
{
TEST(SetupTransfer, ChallengeRequiredAndConsumedEvenIfAuthenticationFails)
{
    setup_transfer_t t = {};
    uint8_t fragment[20] = {1};
    uint8_t last[14] = {2};
    EXPECT_FALSE(setup_write(&t, fragment, sizeof(fragment)));
    ASSERT_TRUE(setup_begin(&t));
    ASSERT_TRUE(setup_write(&t, fragment, sizeof(fragment)));
    ASSERT_TRUE(setup_write(&t, last, sizeof(last)));
    EXPECT_EQ(t.length, 32u);
    EXPECT_TRUE(t.busy);
    EXPECT_FALSE(setup_begin(&t));
    EXPECT_FALSE(setup_write(&t, fragment, sizeof(fragment)));
    EXPECT_EQ(setup_read(&t, nullptr, 0, fragment, sizeof(fragment)), 1u);
    EXPECT_EQ(fragment[0], 0);
    t.busy = false;
    EXPECT_FALSE(setup_write(&t, last, sizeof(last)));
    EXPECT_EQ(setup_read(&t, nullptr, 0, fragment, sizeof(fragment)), 1u);
    EXPECT_EQ(fragment[0], 3);
    ASSERT_TRUE(setup_begin(&t));
    EXPECT_EQ(t.length, 0u);
}

TEST(SetupTransfer, RejectsInvalidSizesAndResponseNonces)
{
    setup_transfer_t t = {};
    uint8_t fragment[21] = {1, 0x80};
    uint8_t last[20] = {2};
    ASSERT_TRUE(setup_begin(&t));
    EXPECT_FALSE(setup_write(&t, fragment, 0));
    EXPECT_FALSE(setup_write(&t, fragment, 1));
    EXPECT_FALSE(setup_write(&t, fragment, 21));
    EXPECT_FALSE(setup_write(&t, last, sizeof(last)));
    ASSERT_TRUE(setup_begin(&t));
    EXPECT_TRUE(setup_write(&t, fragment, 20));
    EXPECT_FALSE(setup_write(&t, last, sizeof(last)));
    ASSERT_TRUE(setup_begin(&t));
    fragment[1] = 0;
    for (size_t i = 0; i < sizeof(t.request) / 19; ++i) {
        ASSERT_TRUE(setup_write(&t, fragment, 20));
    }
    EXPECT_FALSE(setup_write(&t, last, sizeof(last)));
    EXPECT_FALSE(t.busy);
}

TEST(SetupTransfer, ReadsAreIdempotentAndNextConsumesExactlyOnePage)
{
    setup_transfer_t t = {};
    uint8_t reply[40] = {};
    for (size_t i = 0; i < sizeof(reply); ++i)
        reply[i] = i;
    uint8_t page[21];
    uint8_t next = 3;
    EXPECT_FALSE(setup_write(&t, &next, 1));
    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(setup_read(&t, reply, sizeof(reply), page, sizeof(page)), 21u);
        EXPECT_EQ(page[0], 1);
        EXPECT_EQ(memcmp(page + 1, reply, 20), 0);
    }
    ASSERT_TRUE(setup_write(&t, &next, 1));
    EXPECT_FALSE(setup_write(&t, &next, 1));
    EXPECT_EQ(setup_read(&t, reply, sizeof(reply), page, sizeof(page)), 21u);
    EXPECT_EQ(page[0], 2);
    EXPECT_EQ(memcmp(page + 1, reply + 20, 20), 0);
    EXPECT_FALSE(setup_write(&t, &next, 1));
}
}  // namespace

namespace
{
bool saved;
int touches;
int writes;
std::string response;
const setup_actions_t actions = {
    [] { return saved; },
    [] { ++touches; },
    [] { return strdup("info result"); },
    [] { return strdup("scan result"); },
    [](const char *form, const char **error) {
        ++writes;
        if (strcmp(form, "ssid=Cafe") != 0)
            return SAVE_CONNECTION_FAILED;
        saved = true;
        return SAVE_STA;
    },
};

// Only the PSA calls are replaced. Simulate authentication failure with
// the first nonce byte and check the reply's direction bit.
size_t request(const std::string &cmd, bool authenticated = true)
{
    uint8_t text[SETUP_TEXT_MAX + 1] = {};
    setup_transfer_t t = {};
    t.request[0] = authenticated ? 5 : 0;
    t.length = SETUP_NONCE + cmd.size() + SETUP_TAG;
    memcpy(t.request + SETUP_NONCE, cmd.data(), cmd.size());
    auto length = setup_process(
        &actions, &t, text,
        [](const uint8_t *packet, size_t n, uint8_t *out) -> size_t {
            size_t count = n - SETUP_NONCE - SETUP_TAG;
            memcpy(out, packet + SETUP_NONCE, count);
            return packet[0] == 5 ? count : 0;
        },
        [](const uint8_t *nonce, const char *reply) -> size_t {
            EXPECT_EQ(nonce[0], 0x85);
            response = reply;
            return response.size() + SETUP_TAG;
        });
    EXPECT_EQ(text[0], 0);
    return length;
}

TEST(SetupCommands, OnlyAuthenticatedCommandsReachSetup)
{
    saved = false;
    touches = writes = 0;
    EXPECT_EQ(request("save:ssid=Cafe", false), 0u);
    EXPECT_EQ(request(std::string("save:ssid=Cafe\0bad", 18)), 0u);
    EXPECT_EQ(touches, 0);
    EXPECT_EQ(writes, 0);
    EXPECT_GT(request("info"), 0u);
    EXPECT_EQ(response, "info result");
    EXPECT_GT(request("scan"), 0u);
    EXPECT_EQ(response, "scan result");
    EXPECT_EQ(request("unknown"), 0u);
}

TEST(SetupCommands, FirstSuccessfulSaveWinsAcrossTransports)
{
    const char *error = nullptr;
    saved = false;
    writes = 0;
    EXPECT_GT(request("save:ssid=bad"), 0u);
    EXPECT_EQ(response, "failed");
    EXPECT_GT(request("save:ssid=Cafe"), 0u);
    EXPECT_EQ(response, "ok");
    EXPECT_EQ(setup_save(&actions, "ssid=Cafe", &error), SAVE_INVALID);
    EXPECT_EQ(writes, 2);

    saved = false;
    EXPECT_EQ(setup_save(&actions, "ssid=Cafe", &error), SAVE_STA);
    EXPECT_EQ(request("save:ssid=Cafe"), 0u);
    EXPECT_EQ(writes, 3);
}

TEST(SetupCommands, UnrepresentableSsidsDoNotHideOtherNetworks)
{
    std::vector<std::string> visible;
    for (const char *ssid : {"", "Cafe", "\xff", "\xe2\x82", "\xc0\x80", "\xed\xa0\x80", "台北",
                             "\xf4\x90\x80\x80", "🏡"}) {
        if (setup_ssid_visible(reinterpret_cast<const uint8_t *>(ssid)))
            visible.emplace_back(ssid);
    }
    EXPECT_EQ(visible, (std::vector<std::string>{"Cafe", "台北", "🏡"}));
}
}  // namespace

TEST(SetupTransfer, UnauthenticatedTimeoutRetriesUntilDisconnected)
{
    setup_deadline_t deadline = {SETUP_AUTH_MS, false};
    bool terminate = false;
    EXPECT_EQ(setup_deadline_check(&deadline, 1, &terminate), SETUP_AUTH_MS - 1);
    EXPECT_FALSE(terminate);
    EXPECT_EQ(setup_deadline_check(&deadline, SETUP_AUTH_MS, &terminate), SETUP_RETRY_MS);
    EXPECT_TRUE(terminate);
    EXPECT_EQ(setup_deadline_check(&deadline, SETUP_AUTH_MS + 1, &terminate), SETUP_RETRY_MS - 1);
    EXPECT_FALSE(terminate);
    EXPECT_EQ(setup_deadline_check(&deadline, SETUP_AUTH_MS + SETUP_RETRY_MS, &terminate),
              SETUP_RETRY_MS);
    EXPECT_TRUE(terminate);
    deadline.next_ms = 0;
    EXPECT_EQ(setup_deadline_check(&deadline, 40000, &terminate), 0u);
    EXPECT_FALSE(terminate);
}

TEST(SetupTransfer, StaleDeadlineCannotEvictNewOrAuthenticatedConnection)
{
    bool terminate = true;
    setup_deadline_t deadline = {29000 + SETUP_AUTH_MS, false};
    EXPECT_EQ(setup_deadline_check(&deadline, 30000, &terminate), 29000u);
    EXPECT_FALSE(terminate);
    deadline.authenticated = true;
    EXPECT_EQ(setup_deadline_check(&deadline, 60000, &terminate), 0u);
    EXPECT_FALSE(terminate);
}

TEST(SetupTransfer, StuckTerminationRecoversOnlyTheBluetoothHost)
{
    static int disconnects, resets;
    auto disconnect = [] { ++disconnects; };
    auto recover = [] { ++resets; };
    uint8_t attempts = 0;
    disconnects = resets = 0;
    setup_drop_idle(&attempts, false, disconnect, recover);
    setup_drop_idle(&attempts, true, disconnect, recover);
    EXPECT_EQ(disconnects, 1);
    EXPECT_EQ(resets, 1);

    attempts = 0;
    disconnects = resets = 0;
    setup_drop_idle(&attempts, false, disconnect, recover);
    setup_drop_idle(&attempts, false, disconnect, recover);
    EXPECT_EQ(disconnects, 2);
    EXPECT_EQ(resets, 0);
    setup_drop_idle(&attempts, false, disconnect, recover);
    EXPECT_EQ(disconnects, 2);
    EXPECT_EQ(resets, 1);
}
