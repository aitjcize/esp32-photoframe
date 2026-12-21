#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "rotation_source.h"

namespace
{

schedule_t Sched(const char *id, std::vector<const char *> rules,
                 rule_source_t source = RULE_SOURCE_STORAGE)
{
    schedule_t s = {};
    snprintf(s.id, sizeof(s.id), "%s", id);
    for (const char *r : rules) {
        snprintf(s.rules[s.n_rules++], SCHEDULE_RULE_MAX_LEN, "%s", r);
    }
    s.source = source;
    return s;
}

// Parses `json` against `cur`; the count, or -1 with *err
int Parse(const char *json, std::vector<schedule_t> &out, const std::vector<schedule_t> &cur = {},
          std::string *err = nullptr)
{
    out.assign(SCHEDULE_MAX_RULES, schedule_t{});
    cJSON *arr = cJSON_Parse(json);
    char msg[128];
    int n = schedules_from_json(arr, cur.data(), (int) cur.size(), out.data(), SCHEDULE_MAX_RULES,
                                msg, sizeof(msg));
    cJSON_Delete(arr);
    if (err) {
        *err = msg;
    }
    if (n >= 0) {
        out.resize(n);
    }
    return n;
}

std::string Json(const std::vector<schedule_t> &s, bool full)
{
    cJSON *arr = schedules_to_json(s.data(), (int) s.size(), full);
    char *str = cJSON_PrintUnformatted(arr);
    std::string out = str;
    cJSON_free(str);
    cJSON_Delete(arr);
    return out;
}

uint32_t counter_value;
uint32_t Counter()
{
    return counter_value++;
}

// A UTC instant
time_t Utc(int y, int mon, int d, int h, int mi)
{
    struct tm t = {};
    t.tm_year = y - 1900;
    t.tm_mon = mon - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    return timegm(&t);
}

class Tz
{
   public:
    explicit Tz(const char *tz)
    {
        const char *old = getenv("TZ");
        had_ = old != nullptr;
        if (had_) {
            old_ = old;
        }
        setenv("TZ", tz, 1);
        tzset();
    }
    ~Tz()
    {
        if (had_) {
            setenv("TZ", old_.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

   private:
    bool had_ = false;
    std::string old_;
};

}  // namespace

TEST(Schedules, Ids)
{
    EXPECT_TRUE(schedule_id_valid("3f9a12c4"));
    EXPECT_FALSE(schedule_id_valid("3F9A12C4"));
    EXPECT_FALSE(schedule_id_valid("3f9a12c"));
    EXPECT_FALSE(schedule_id_valid(""));
    EXPECT_FALSE(schedule_id_valid(nullptr));

    // New ones get ids nobody has, valid ones stay
    std::vector<schedule_t> s = {Sched("00000001", {"0 8 *"}), Sched("", {"0 9 *"}),
                                 Sched("", {"0 10 *"})};
    counter_value = 0;
    EXPECT_TRUE(schedules_assign_ids(s.data(), 3, Counter));
    EXPECT_STREQ(s[0].id, "00000001");
    EXPECT_STREQ(s[1].id, "00000000");
    EXPECT_STREQ(s[2].id, "00000002");  // 1 is taken
    EXPECT_FALSE(schedules_assign_ids(s.data(), 3, Counter));
}

TEST(Schedules, RulesCompareByText)
{
    char out[SCHEDULE_RULE_MAX_LEN];
    ASSERT_TRUE(schedule_rule_normalize("  0\t8   *  ", out, sizeof(out)));
    EXPECT_STREQ(out, "0 8 *");
    ASSERT_TRUE(schedule_rule_normalize("", out, sizeof(out)));
    EXPECT_STREQ(out, "");
    char small[5];
    EXPECT_FALSE(schedule_rule_normalize("0 8 *", small, sizeof(small)));
}

TEST(Schedules, ParsesEveryField)
{
    std::vector<schedule_t> s;
    ASSERT_EQ(Parse(R"([{"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url",
        "url":"https://ha.local/d.png","access_token":"tok","http_header_key":"X-Key",
        "http_header_value":"v","save_downloaded_images":true,"manage_config":true},
        {"id":"","cron":["0 */2 *","0 21 *"],"source":"storage","order":"sequential"}])",
                    s),
              2);
    EXPECT_STREQ(s[0].id, "3f9a12c4");
    EXPECT_EQ(s[0].source, RULE_SOURCE_URL);
    EXPECT_STREQ(s[0].url, "https://ha.local/d.png");
    EXPECT_STREQ(s[0].access_token, "tok");
    EXPECT_STREQ(s[0].header_key, "X-Key");
    EXPECT_STREQ(s[0].header_value, "v");
    EXPECT_TRUE(s[0].save_downloaded);
    EXPECT_TRUE(s[0].manage_config);
    EXPECT_FALSE(s[0].sequential);
    EXPECT_STREQ(s[1].id, "");
    ASSERT_EQ(s[1].n_rules, 2);
    EXPECT_STREQ(s[1].rules[1], "0 21 *");
    EXPECT_TRUE(s[1].sequential);
    EXPECT_EQ(s[1].source, RULE_SOURCE_STORAGE);
}

// A client that doesn't know a field leaves it alone: a server push
// without the owner's token keeps it
TEST(Schedules, OmittedFieldsKeepTheirValue)
{
    schedule_t cur = Sched("3f9a12c4", {"0 8 *"}, RULE_SOURCE_URL);
    snprintf(cur.url, sizeof(cur.url), "http://srv/image");
    snprintf(cur.access_token, sizeof(cur.access_token), "secret");
    cur.manage_config = true;
    std::vector<schedule_t> s;
    ASSERT_EQ(
        Parse(R"([{"id":"3f9a12c4","cron":["0 9 *"]},{"id":"","cron":["0 10 *"]}])", s, {cur}), 2);
    EXPECT_STREQ(s[0].rules[0], "0 9 *");
    EXPECT_EQ(s[0].source, RULE_SOURCE_URL);
    EXPECT_STREQ(s[0].access_token, "secret");
    EXPECT_TRUE(s[0].manage_config);
    // A new one starts from the defaults
    EXPECT_EQ(s[1].source, RULE_SOURCE_STORAGE);
    EXPECT_STREQ(s[1].access_token, "");
    EXPECT_FALSE(s[1].manage_config);
}

TEST(Schedules, RejectsWhatItCannotRun)
{
    std::vector<schedule_t> s;
    std::string err;
    const char *bad[] = {
        R"({})",
        R"([])",
        R"([{"cron":["0 8 *"],"id":"XYZ"}])",
        R"([{"id":"3f9a12c4","cron":["0 8 *"]},{"id":"3f9a12c4","cron":["0 9 *"]}])",
        R"([{"cron":[]}])",
        R"([{"cron":["61 * *"]}])",
        R"([{"cron":[8]}])",
        R"([{"cron":["0 8 *"],"source":""}])",
        R"([{"cron":["0 8 *"],"source":"sdcard"}])",
        R"([{"cron":["0 8 *"],"order":"shuffle"}])",
        R"([{"cron":["0 8 *"],"url":"ftp://x/"}])",
        R"([{"cron":["0 8 *"],"url":3}])",
        R"([{"cron":["0 8 *"],"manage_config":"yes"}])",
        R"([{"cron":["0 1 *","0 2 *","0 3 *","0 4 *"]},
            {"cron":["0 5 *","0 6 *","0 7 *","0 8 *"]}])",
        "[1]",
    };
    for (const char *json : bad) {
        EXPECT_EQ(Parse(json, s, {}, &err), -1) << json;
        EXPECT_FALSE(err.empty()) << json;
    }
    std::string token(SCHEDULE_TOKEN_MAX_LEN, 't');
    std::string json = R"([{"cron":["0 8 *"],"access_token":")" + token + R"("}])";
    EXPECT_EQ(Parse(json.c_str(), s, {}, &err), -1);
    EXPECT_NE(err.find("access_token is too long"), std::string::npos) << err;
    Parse(R"([{"cron":["0 8 *"]},{"cron":["61 * *"]}])", s, {}, &err);
    EXPECT_EQ(err, "Schedule 2: invalid cron rule");
}

// The NVS form leaves the defaults out and reads back the same; a rule
// with a tab compares as the stored text after a reboot (codex review)
TEST(Schedules, StoredFormRoundTrips)
{
    std::vector<schedule_t> s;
    ASSERT_EQ(Parse(R"([{"id":"00000000","cron":["0\t8 *"]},
        {"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url","url":"http://ha/d",
         "access_token":"t","manage_config":true}])",
                    s),
              2);
    EXPECT_EQ(Json(s, false),
              R"([{"id":"00000000","cron":["0 8 *"]},{"id":"3f9a12c4","cron":["*/15 7-9 1-5"],)"
              R"("source":"url","url":"http://ha/d","access_token":"t","manage_config":true}])");
    std::vector<schedule_t> back;
    ASSERT_EQ(Parse(Json(s, false).c_str(), back), 2);
    EXPECT_EQ(Json(back, true), Json(s, true));
    EXPECT_EQ(Json({s[0]}, true),
              R"([{"id":"00000000","cron":["0 8 *"],"source":"storage","order":"random",)"
              R"("url":"","access_token":"","http_header_key":"","http_header_value":"",)"
              R"("save_downloaded_images":false,"manage_config":false}])");
}

namespace
{
int allocs_left;
void *FailingMalloc(size_t size)
{
    return allocs_left-- > 0 ? malloc(size) : nullptr;
}
}  // namespace

// Out of memory anywhere gives no list rather than one missing a field
// that would then be saved (codex review)
TEST(Schedules, OutOfMemoryGivesNoPartialList)
{
    std::vector<schedule_t> s;
    ASSERT_EQ(Parse(R"([{"id":"3f9a12c4","cron":["0 8 *","0 9 *"],"source":"url",
        "url":"http://a/","access_token":"t","manage_config":true},
        {"id":"b71e0a55","cron":["0 20 *"],"access_token":"u"}])",
                    s),
              2);
    const std::string whole = Json(s, false);
    bool done = false;
    for (int n = 0; n < 200 && !done; n++) {
        allocs_left = n;
        cJSON_Hooks hooks = {FailingMalloc, free};
        cJSON_InitHooks(&hooks);
        cJSON *arr = schedules_to_json(s.data(), 2, false);
        char *str = arr ? cJSON_PrintUnformatted(arr) : nullptr;
        cJSON_InitHooks(nullptr);
        if (arr) {
            // Built whole; printing may still have run out
            if (str) {
                EXPECT_EQ(std::string(str), whole) << n;
                done = true;
            }
        }
        free(str);
        cJSON_Delete(arr);
    }
    EXPECT_TRUE(done);
}

// The reporter's frame: a dashboard every 15 minutes on weekday mornings,
// photos every 2 hours the rest of the day (#180)
TEST(Schedules, LatestSlotDecides)
{
    Tz tz("UTC0");
    std::vector<schedule_t> s = {Sched("a", {"*/15 7-9 1-5"}), Sched("b", {"0 */2 *"})};
    // 2026-01-05 is a Monday
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 5, 7, 15)), 0);
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 5, 9, 50)), 0);
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 5, 10, 0)), 1);
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 5, 11, 59)), 1);
    // 08:00 is both's: the first wins
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 5, 8, 0)), 0);
    // Saturday morning: photos
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 1, 10, 8, 30)), 1);
    // Every rule matches within a week; none at all is -1
    schedule_t empty = Sched("c", {});
    EXPECT_EQ(schedules_latest(&empty, 1, Utc(2026, 1, 5, 8, 0)), -1);
}

// A shared minute goes to whichever schedule comes first in the list, not to
// a fixed one: schedules 2 and 3 tie, then the list is reordered
TEST(Schedules, SharedMinuteGoesToTheFirstInTheList)
{
    Tz tz("UTC0");
    std::vector<schedule_t> s = {Sched("a", {"0 7 *"}), Sched("b", {"0 18 0"}),
                                 Sched("c", {"0 */6 0,6"})};
    auto in_force = [&](time_t t) { return std::string(s[schedules_latest(s.data(), 3, t)].id); };
    // 2026-01-04 is a Sunday: 18:00 is both b's and c's
    EXPECT_EQ(in_force(Utc(2026, 1, 4, 18, 0)), "b");
    std::swap(s[1], s[2]);
    EXPECT_EQ(in_force(Utc(2026, 1, 4, 18, 0)), "c");
    // A minute only one has
    EXPECT_EQ(in_force(Utc(2026, 1, 4, 12, 30)), "c");
    EXPECT_EQ(in_force(Utc(2026, 1, 5, 7, 30)), "a");
}

// Storage at midnight, the URL at 01:45. In the second 01:15 after the
// clocks fall back, the first 01:45 was 30 minutes ago (codex review)
TEST(Schedules, LatestSlotAcrossFallBack)
{
    Tz tz("PST8PDT,M3.2.0,M11.1.0");
    std::vector<schedule_t> s = {Sched("a", {"0 0 *"}), Sched("b", {"45 1 *"})};
    // 2026-11-01 01:15 PST = 09:15 UTC; 01:45 PDT was 08:45 UTC
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 11, 1, 9, 15)), 1);
    // In the first 01:15 (PDT) only midnight has come
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 11, 1, 8, 15)), 0);
}

// 02:30 never happens on the day the clocks spring forward
TEST(Schedules, LatestSlotAcrossSpringForward)
{
    Tz tz("PST8PDT,M3.2.0,M11.1.0");
    std::vector<schedule_t> s = {Sched("a", {"30 2 *"}), Sched("b", {"0 0 *"})};
    // 2026-03-08 03:10 PDT = 10:10 UTC
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 3, 8, 10, 10)), 1);
    // The next day 02:30 comes: 2026-03-09 02:40 PDT = 09:40 UTC
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 3, 9, 9, 40)), 0);
}

// Weekly rules whose hour the clocks skip: the latest slot that actually
// came is a week before that (codex review)
TEST(Schedules, LatestWeeklySlotPastASkippedOne)
{
    Tz tz("PST8PDT,M3.2.0,M11.1.0");
    std::vector<schedule_t> s = {Sched("a", {"15 2 0"}), Sched("b", {"45 2 0"})};
    // 2026-03-09 10:00 PDT = 17:00 UTC; neither ran on 03-08, b last on 03-01
    EXPECT_EQ(schedules_latest(s.data(), 2, Utc(2026, 3, 9, 17, 0)), 1);
}

TEST(Schedules, CarryRulesByText)
{
    std::vector<schedule_t> s = {Sched("a", {"0 7 *", "0 8 *"}),
                                 Sched("b", {"0 12 *"}, RULE_SOURCE_URL), Sched("c", {"0 20 *"})};
    // 0 8 * goes, 0 21 * is new, c loses its only rule
    const char *rules[] = {"0 12 *", "0 7 *", "0 21 *"};
    int n = schedules_carry_rules(s.data(), 3, rules, 3);
    ASSERT_EQ(n, 2);
    EXPECT_STREQ(s[0].id, "a");
    ASSERT_EQ(s[0].n_rules, 2);
    EXPECT_STREQ(s[0].rules[0], "0 7 *");
    EXPECT_STREQ(s[0].rules[1], "0 21 *");
    EXPECT_STREQ(s[1].id, "b");
    EXPECT_EQ(s[1].source, RULE_SOURCE_URL);
    ASSERT_EQ(s[1].n_rules, 1);

    // Each old rule is taken once; nothing matches: all to the first
    std::vector<schedule_t> t = {Sched("a", {"0 7 *"}), Sched("b", {"0 7 *"})};
    const char *dup[] = {"0 7 *", "0 7 *", "0 7 *"};
    ASSERT_EQ(schedules_carry_rules(t.data(), 2, dup, 3), 2);
    EXPECT_EQ(t[0].n_rules, 2);
    EXPECT_EQ(t[1].n_rules, 1);
    const char *fresh[] = {"0 9 *"};
    ASSERT_EQ(schedules_carry_rules(t.data(), 2, fresh, 1), 1);
    EXPECT_STREQ(t[0].id, "a");
    EXPECT_STREQ(t[0].rules[0], "0 9 *");
}

// A server may push config only when every schedule on it allows it
TEST(Schedules, MayManageNeedsEveryScheduleOnTheServer)
{
    std::vector<schedule_t> s = {Sched("a", {"0 7 *"}, RULE_SOURCE_URL), Sched("b", {"0 8 *"}),
                                 Sched("c", {"0 9 *"}, RULE_SOURCE_URL)};
    snprintf(s[0].url, sizeof(s[0].url), "http://srv:9607/image/a");
    snprintf(s[1].url, sizeof(s[1].url), "HTTP://SRV:9607/image/b");
    snprintf(s[2].url, sizeof(s[2].url), "http://ha.local/dash.png");
    s[0].manage_config = true;
    s[2].manage_config = true;

    // b's URL is dormant (it rotates from storage), so it has no say
    EXPECT_TRUE(schedules_may_manage(s.data(), 3, "http://srv:9607/image/a"));
    EXPECT_TRUE(schedules_may_manage(s.data(), 3, "http://ha.local/other"));
    // Fetching from the same server, it must agree
    s[1].source = RULE_SOURCE_URL;
    EXPECT_FALSE(schedules_may_manage(s.data(), 3, "http://srv:9607/image/a"));
    s[1].manage_config = true;
    EXPECT_TRUE(schedules_may_manage(s.data(), 3, "http://srv:9607/image/a"));
    // Another port is another server, and one no schedule names never may
    EXPECT_FALSE(schedules_may_manage(s.data(), 3, "http://srv:9608/image/a"));
    EXPECT_FALSE(schedules_may_manage(s.data(), 0, "http://srv:9607/image/a"));
}
