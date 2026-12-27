// What the frame tells the status update URL about itself, and when. Each test is
// its own process (ctest), as going to sleep is final.
#include <gtest/gtest.h>

#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "config_manager.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "notify_post.h"
#include "status_report.h"
#include "tailscale.h"
}

namespace
{
struct Sent {
    std::string url, state, token, url_after;
};
std::vector<Sent> sent;
int http_status;
bool connected;
std::function<void()> during_post;
std::string waited_for;

const char *kUrl = "http://nas.local:9607/image";
const char *kStatusUrl = "http://nas.local:9607/api/frame-status";
const int64_t kMinute = 60 * 1000000LL;

std::string StatusUrl()
{
    char url[STATUS_URL_MAX_LEN];
    bool set = config_manager_copy_status_url(url);
    EXPECT_EQ(set, url[0] != '\0');
    return url;
}
}  // namespace

extern "C" {
bool wifi_manager_is_connected(void)
{
    return connected;
}

frame_route_t tailscale_notify_route(const char *, const char *)
{
    return ROUTE_NORMAL;
}

frame_route_t tailscale_route(const char *url)
{
    waited_for = url;
    return ROUTE_NORMAL;
}

bool tailscale_needed(const char *url)
{
    return strstr(url, ".ts.net") != nullptr;
}

esp_err_t notify_post(const notify_target_t *to, const char *state, notify_result_t *result)
{
    sent.push_back({to->url, state, to->login ? to->login->access_token : "none"});
    if (during_post) {
        during_post();
    }
    sent.back().url_after = to->url;
    result->status = http_status;
    return http_status == 200 ? ESP_OK : ESP_FAIL;
}
}

class StatusReportTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        sent.clear();
        http_status = 200;
        connected = true;
        during_post = nullptr;
        waited_for.clear();
        test_esp_timer_now_us = kMinute;
        ASSERT_EQ(config_manager_init(), ESP_OK);
        ASSERT_EQ(status_report_init(), ESP_OK);
        SetSchedules({kUrl});
        ASSERT_EQ(config_manager_set_status_url(kStatusUrl), ESP_OK);
    }

    // One for each URL, "" for storage, with the tokens token0, token1...
    void SetSchedules(const std::vector<std::string> &urls)
    {
        std::vector<schedule_t> s(urls.size());
        for (size_t i = 0; i < s.size(); i++) {
            s[i].n_rules = 1;
            snprintf(s[i].rules[0], sizeof(s[i].rules[0]), "%d * * * *", (int) i);
            s[i].source = urls[i].empty() ? RULE_SOURCE_STORAGE : RULE_SOURCE_URL;
            snprintf(s[i].url, sizeof(s[i].url), "%s", urls[i].c_str());
            snprintf(s[i].access_token, sizeof(s[i].access_token), "token%d", (int) i);
        }
        ASSERT_EQ(config_manager_set_schedules(s.data(), (int) s.size()), ESP_OK);
    }
};

// A wake from storage starts Tailscale and waits for it only for such an address
TEST_F(StatusReportTest, WaitsForTailscaleOnlyIfTheUrlNeedsIt)
{
    EXPECT_FALSE(status_report_needs_tailscale());
    ASSERT_EQ(config_manager_set_status_url("http://nas.tail1234.ts.net/api/frame-status"), ESP_OK);
    EXPECT_TRUE(status_report_needs_tailscale());
    status_report_wait_tailscale();
    EXPECT_EQ(waited_for, "http://nas.tail1234.ts.net/api/frame-status");
    waited_for.clear();
    ASSERT_EQ(config_manager_set_status_url(""), ESP_OK);
    EXPECT_FALSE(status_report_needs_tailscale());
    status_report_wait_tailscale();
    EXPECT_EQ(waited_for, "");
}

TEST_F(StatusReportTest, TellsNobodyWithoutAUrl)
{
    ASSERT_EQ(config_manager_set_status_url(""), ESP_OK);
    EXPECT_FALSE(status_report_wanted());
    status_report_awake();
    status_report_tick();
    status_report_offline();
    EXPECT_TRUE(sent.empty());
}

TEST_F(StatusReportTest, SendsTheLoginOfAScheduleOnTheSameServer)
{
    SetSchedules({"", "http://other.local/image", kUrl});
    EXPECT_TRUE(status_report_wanted());
    status_report_offline();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].url, kStatusUrl);
    EXPECT_EQ(sent[0].state, "offline");
    EXPECT_EQ(sent[0].token, "token2");
}

// Changed while the report is on its way, or waits for another
TEST_F(StatusReportTest, AChangeOfUrlCantTakeTheLoginAlong)
{
    during_post = [] { config_manager_set_status_url("http://other.local/status"); };
    status_report_awake();
    status_report_tick();
    during_post = nullptr;
    status_report_tick();
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].url, kStatusUrl);
    EXPECT_EQ(sent[0].url_after, kStatusUrl);
    EXPECT_EQ(sent[1].url, "http://other.local/status");
    EXPECT_EQ(sent[1].token, "none");
}

TEST_F(StatusReportTest, SendsNoLoginToAnyOtherServer)
{
    status_report_awake();
    for (const char *url : {"http://nas.local/status", "https://nas.local:9607/status",
                            "http://nas.local.example:9607/status"}) {
        sent.clear();
        ASSERT_EQ(config_manager_set_status_url(url), ESP_OK);
        status_report_tick();
        ASSERT_EQ(sent.size(), 1u) << url;
        EXPECT_EQ(sent[0].token, "none") << url;
    }
}

TEST_F(StatusReportTest, KeepsTheUrlWhenTheServerRefuses)
{
    http_status = 404;
    status_report_awake();
    status_report_tick();
    EXPECT_EQ(StatusUrl(), kStatusUrl);
    status_report_offline();
    EXPECT_EQ(sent.size(), 2u);
}

TEST_F(StatusReportTest, AScheduledWakeIsNotReportedOnline)
{
    status_report_tick();
    EXPECT_TRUE(sent.empty());
}

TEST_F(StatusReportTest, AnAwakeFrameReportsOnceConnectedAndThenRegularly)
{
    status_report_awake();
    connected = false;
    status_report_tick();
    EXPECT_TRUE(sent.empty());
    connected = true;
    status_report_tick();
    status_report_tick();
    EXPECT_EQ(sent.size(), 1u);
    test_esp_timer_now_us += 5 * kMinute - 1;
    status_report_tick();
    EXPECT_EQ(sent.size(), 1u);
    test_esp_timer_now_us += 1;
    status_report_tick();
    EXPECT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[1].state, "online");
}

TEST_F(StatusReportTest, ReportsAtOnceToANewUrl)
{
    status_report_awake();
    status_report_tick();
    ASSERT_EQ(config_manager_set_status_url("http://other.local/status"), ESP_OK);
    status_report_tick();
    status_report_tick();
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[1].url, "http://other.local/status");
}

TEST_F(StatusReportTest, TriesAgainSoonerAfterAFailure)
{
    status_report_awake();
    http_status = 0;
    status_report_tick();
    test_esp_timer_now_us += kMinute;
    http_status = 200;
    status_report_tick();
    EXPECT_EQ(sent.size(), 2u);
    // It answers again, so it is told of the sleep
    status_report_offline();
    EXPECT_EQ(sent.size(), 3u);
}

TEST_F(StatusReportTest, SleepsWithoutWaitingForAServerThatIsAway)
{
    status_report_fetched(kUrl, false);
    // Says nothing about this one
    status_report_fetched("http://other.local/image", true);
    status_report_offline();
    EXPECT_TRUE(sent.empty());
}

// Another report was on its way, and found the server gone
TEST_F(StatusReportTest, NorAfterWaitingForAReportThatFailed)
{
    test_semaphore_during_take = [] { status_report_fetched(kUrl, false); };
    status_report_offline();
    EXPECT_TRUE(sent.empty());
}

TEST_F(StatusReportTest, AnotherServerBeingAwayDoesNotMatter)
{
    status_report_fetched("http://other.local/image", false);
    status_report_offline();
    EXPECT_EQ(sent.size(), 1u);
}

TEST_F(StatusReportTest, NothingFollowsTheOfflineReport)
{
    status_report_awake();
    during_post = [] { status_report_tick(); };
    status_report_offline();
    status_report_tick();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].state, "offline");
}

TEST_F(StatusReportTest, SleepsEvenIfAReportHangs)
{
    test_semaphore_take_fails = 1;
    status_report_offline();
    test_semaphore_take_fails = 0;
    EXPECT_TRUE(sent.empty());
}
