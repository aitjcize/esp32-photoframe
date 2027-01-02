// Firmware update decisions (ota_policy.c): which asset of a GitHub release
// this board installs, when a check installs on its own, and what a boot
// does with firmware still on trial after an update.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "config.h"
#include "ha_integration.h"
#include "http_header.h"
#include "ota_policy.h"
#include "version.h"
}

extern "C" esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *key, char *buf,
                                                 size_t size)
{
    const char *value = strcmp(key, "X-OTA-Channel") == 0 ? req->channel : req->version;
    if (!value) {
        return ESP_ERR_NOT_FOUND;
    }
    if (strlen(value) >= size) {
        return ESP_ERR_INVALID_SIZE;
    }
    strcpy(buf, value);
    return ESP_OK;
}

namespace
{

TEST(OtaChannel, OnlyOmittedHttpHeadersAllowALegacyInstall)
{
    auto accepted = [](httpd_req_t req) {
        char channel[8], version[32];
        ota_target_t target = {};
        target.channel =
            get_header(&req, "X-OTA-Channel", channel, sizeof(channel)) ? channel : nullptr;
        target.version =
            get_header(&req, "X-OTA-Version", version, sizeof(version)) ? version : nullptr;
        return ota_target_matches(&target, true, "dev-abcdef0", 1);
    };
    EXPECT_TRUE(accepted({nullptr, nullptr}));
    EXPECT_TRUE(accepted({"dev", "dev-abcdef0"}));
    EXPECT_FALSE(accepted({"", ""}));
    EXPECT_FALSE(accepted({"", nullptr}));
    EXPECT_FALSE(accepted({"dev", nullptr}));
    EXPECT_FALSE(accepted({"too-long", "dev-abcdef0"}));
}

TEST(OtaChannel, RequiresOneCompleteChannelName)
{
    bool dev = false;
    auto parse = [&](std::string json) {
        return ota_parse_channel(json.c_str(), json.size(), &dev);
    };
    EXPECT_TRUE(parse(R"({"channel":"dev"})"));
    EXPECT_TRUE(dev);
    EXPECT_TRUE(parse(R"({"channel":"stable"})"));
    EXPECT_FALSE(dev);
    EXPECT_FALSE(parse(R"({"channel":"dev\u0000invalid"})"));
    EXPECT_FALSE(parse(R"({"channel\u0000other":"dev"})"));
    EXPECT_FALSE(parse(R"({"channel":"dev","channel":"stable"})"));
    EXPECT_FALSE(parse(R"({"channel":"beta"})"));
    EXPECT_FALSE(parse(R"({"channel":"dev"})" + std::string(1, '\0')));
    EXPECT_FALSE(parse("null"));
}

TEST(OtaChannel, HomeAssistantReplyBindsOfferAndPreservesRotationVeto)
{
    bool rotate = true;
    auto reply = [&](const std::string &body) {
        return ha_parse_reply(body.c_str(), body.size(), {"dev", 7}, &rotate);
    };
    auto request = reply(
        R"({"rotate":false,"install_update":true,"install_channel":"dev","install_version":"dev-abc1234"})");
    EXPECT_FALSE(rotate);
    ASSERT_EQ(request.channel.generation, 7u);
    const auto target = ota_request_target(&request);
    EXPECT_TRUE(ota_target_matches(&target, true, "dev-abc1234", 7));
    EXPECT_FALSE(ota_target_matches(&target, true, "dev-0000000", 7));
    EXPECT_FALSE(ota_target_matches(&target, true, "dev-abc1234", 9));
    rotate = true;
    request = reply(
        R"({"rotate":false,"install_update":true,"install_channel":"stable","install_version":"v2.1.0"})");
    EXPECT_FALSE(rotate);
    EXPECT_EQ(request.channel.generation, 0u);

    request = reply(R"({"install_update":true})");
    ASSERT_EQ(request.channel.generation, 7u);
    const auto legacy = ota_request_target(&request);
    EXPECT_TRUE(ota_target_matches(&legacy, true, "dev-abc1234", 7));
    EXPECT_FALSE(ota_target_matches(&legacy, true, "dev-abc1234", 8));
}

TEST(OtaChannel, EscapedNulInInstallTargetStillHonorsRotationVeto)
{
    const std::string body =
        R"({"rotate":false,"install_update":true,"install_channel":"stable","install_version":"v1\u0000dev"})";
    bool rotate = true;
    const auto request = ha_parse_reply(body.c_str(), body.size(), {"stable", 1}, &rotate);
    EXPECT_FALSE(rotate);
    EXPECT_EQ(request.channel.generation, 0u);
}

TEST(OtaChannel, EscapedNulCannotTurnAnotherKeyIntoARotationVeto)
{
    const std::string body = R"({"rotate\u0000other":false,"rotate":true,"install_update":true})";
    bool rotate = true;
    const auto request = ha_parse_reply(body.c_str(), body.size(), {"stable", 1}, &rotate);
    EXPECT_TRUE(rotate);
    EXPECT_EQ(request.channel.generation, 0u);
}

TEST(OtaChannel, InvalidUnicodeEscapesCannotTruncateTheTargetOrRotationKey)
{
    bool rotate = true;
    const std::string body =
        R"({"rotate\uZZZZother":false,"rotate":true,"install_update":true,"install_channel":"stable","install_version":"v1\uZZZZsuffix"})";
    const auto request = ha_parse_reply(body.c_str(), body.size(), {"stable", 1}, &rotate);
    EXPECT_TRUE(rotate);
    EXPECT_EQ(request.channel.generation, 0u);

    const std::string veto =
        R"({"rotate":false,"install_update":true,"install_channel":"stable","install_version":"v1\uZZZZsuffix"})";
    EXPECT_EQ(ha_parse_reply(veto.c_str(), veto.size(), {"stable", 1}, &rotate).channel.generation,
              0u);
    EXPECT_FALSE(rotate);
}

TEST(OtaChannel, MalformedOrPartialHandoverNeverRequestsLatest)
{
    auto rejected = [](const std::string &body) {
        return !ha_parse_reply(body.c_str(), body.size(), {"stable", 1}, nullptr)
                    .channel.generation;
    };
    EXPECT_TRUE(rejected("{}"));
    EXPECT_TRUE(rejected(R"({"install_update":"true"})"));
    EXPECT_TRUE(rejected(R"({"install_update":true,"install_update":false})"));
    EXPECT_TRUE(rejected(R"({"install_update":true,"install_channel":"stable"})"));
    EXPECT_TRUE(rejected(R"({"install_update":true,"install_version":"v1"})"));
    EXPECT_TRUE(
        rejected(R"({"install_update":true,"install_channel":null,"install_version":null})"));
    EXPECT_TRUE(
        rejected(R"({"install_update":true,"install_channel":"stable","install_version":""})"));
    EXPECT_TRUE(rejected(
        R"({"install_update":true,"install_channel":"stable","install_version":"v1\u0000dev"})"));
    EXPECT_TRUE(rejected(
        R"({"install_update":true,"install_channel":"stable","install_version":"v1","install_version":"v2"})"));
    EXPECT_TRUE(rejected(R"({"install_update":true})" + std::string(1, '\0')));
    EXPECT_TRUE(rejected(R"({"install_update":true}garbage)"));
    EXPECT_TRUE(
        rejected(R"({"install_update":true,"install_channel":"stable","install_version":")" +
                 std::string(32, 'a') + R"("})"));
}

TEST(OtaChannel, OnlyInstallsTheDisplayedOffer)
{
    const ota_target_t shown = {"stable", "v2.1.0", 0};
    const ota_target_t legacy = {};
    const ota_target_t partial = {"stable", nullptr, 0};
    EXPECT_TRUE(ota_target_matches(&shown, false, "v2.1.0", 3));
    EXPECT_FALSE(ota_target_matches(&shown, true, "v2.1.0", 3));
    EXPECT_FALSE(ota_target_matches(&shown, false, "v2.2.0", 3));
    EXPECT_FALSE(ota_target_matches(&partial, false, "v2.1.0", 3));
    EXPECT_TRUE(ota_target_matches(&legacy, true, "dev-abcdef0", 3));
}

TEST(OtaChannel, SwitchCancelsHaInstallDuringBootDelayOrWakeRotation)
{
    const ota_target_t request = {nullptr, nullptr, 1};
    EXPECT_TRUE(ota_target_matches(&request, false, "v2.1.0", 1));
    EXPECT_FALSE(ota_target_matches(&request, true, "dev-abcdef0", 2));
    EXPECT_FALSE(ota_target_matches(&request, false, "v2.1.0", 3));
}

TEST(OtaChannel, DevDescriptorMustMatchCheckedProjectAndVersion)
{
    auto matches = [](const char *project, const char *version) {
        return ota_image_matches(project, version, "esp32-photoframe", "dev-abcdef0");
    };
    EXPECT_TRUE(matches("esp32-photoframe", "dev-abcdef0"));
    EXPECT_FALSE(matches("other", "dev-abcdef0"));
    EXPECT_FALSE(matches("esp32-photoframe", "dev-abcdef1"));
    EXPECT_FALSE(matches("esp32-photoframe", "dev-abcdef01"));
    EXPECT_FALSE(matches("esp32-photoframe", "v2.1.0"));
}

struct Parsed {
    bool ok;
    std::string version;
    std::string url;
};

Parsed ParseRelease(const std::string &json, const char *board = "reterminal_e1002",
                    size_t url_len = 256)
{
    char version[32] = "unset";
    char url[256] = "unset";
    Parsed p;
    p.ok = ota_release_parse(json.c_str(), board, version, sizeof(version), url, url_len);
    p.version = version;
    p.url = url;
    return p;
}

std::string Asset(const std::string &name, const std::string &url)
{
    return R"({"name":")" + name + R"(","size":1234,"browser_download_url":")" + url + "\"}";
}

const char *kBase = "https://github.com/aitjcize/esp32-photoframe/releases/download/v2.21.0/";

// --- release parsing -----------------------------------------------------------

TEST(OtaReleaseParse, PicksThisBoardsBinary)
{
    std::string json =
        std::string(R"({"tag_name":"v2.21.0","assets":[)") +
        Asset("esp32-photoframe-reterminal_e1002-merged.bin", std::string(kBase) + "merged.bin") +
        "," + Asset("esp32-photoframe-reterminal_e1003.bin", std::string(kBase) + "e1003.bin") +
        "," + Asset("esp32-photoframe-reterminal_e1002.bin", std::string(kBase) + "e1002.bin") +
        "]}";
    Parsed p = ParseRelease(json);
    ASSERT_TRUE(p.ok);
    EXPECT_EQ(p.version, "v2.21.0");
    EXPECT_EQ(p.url, std::string(kBase) + "e1002.bin");
}

TEST(OtaReleaseParse, BoardNameMustMatchExactly)
{
    std::string json = std::string(R"({"tag_name":"v1","assets":[)") +
                       Asset("esp32-photoframe-reterminal_e1002x.bin", "https://x/a") + "," +
                       Asset("ESP32-PHOTOFRAME-RETERMINAL_E1002.BIN", "https://x/b") + "]}";
    EXPECT_FALSE(ParseRelease(json).ok);
}

// Firmware over plain http would arrive without TLS; a cut-off address would
// download nothing sensible
TEST(OtaReleaseParse, SkipsAssetsWithUnusableAddresses)
{
    const std::string name = "esp32-photoframe-reterminal_e1002.bin";
    std::string json = std::string(R"({"tag_name":"v3","assets":[)") +
                       Asset(name, "http://insecure/fw.bin") + "," + R"({"name":")" + name +
                       R"(","browser_download_url":7},)" + R"({"name":")" + name + R"("},)" +
                       Asset(name, "https://ok/fw.bin") + "]}";
    Parsed p = ParseRelease(json);
    ASSERT_TRUE(p.ok);
    EXPECT_EQ(p.url, "https://ok/fw.bin");

    std::string only_http =
        std::string(R"({"tag_name":"v3","assets":[)") + Asset(name, "http://x/fw.bin") + "]}";
    EXPECT_FALSE(ParseRelease(only_http).ok);
}

TEST(OtaReleaseParse, AddressMustFitTheBuffer)
{
    const std::string name = "esp32-photoframe-reterminal_e1002.bin";
    std::string url = "https://h/" + std::string(30, 'a');  // 40 characters
    std::string json = std::string(R"({"tag_name":"v3","assets":[)") + Asset(name, url) + "]}";
    EXPECT_FALSE(ParseRelease(json, "reterminal_e1002", url.size()).ok);
    Parsed p = ParseRelease(json, "reterminal_e1002", url.size() + 1);
    ASSERT_TRUE(p.ok);
    EXPECT_EQ(p.url, url);
}

TEST(OtaReleaseParse, MalformedResponsesFail)
{
    for (const char *json : {
             "not json",
             "",
             R"({"assets":[]})",
             R"({"tag_name":5,"assets":[]})",
             R"({"tag_name":"v1"})",
             R"({"tag_name":"v1","assets":{}})",
             R"({"tag_name":"v1","assets":[]})",
             R"({"tag_name":"v1","assets":[{"name":1},"x"]})",
         }) {
        EXPECT_FALSE(ParseRelease(json).ok) << json;
    }
}

TEST(OtaReleaseParse, LongTagIsCutToTheVersionBuffer)
{
    std::string tag(50, 'v');
    std::string json = R"({"tag_name":")" + tag + R"(","assets":[)" +
                       Asset("esp32-photoframe-b.bin", "https://x/fw.bin") + "]}";
    Parsed p = ParseRelease(json, "b");
    ASSERT_TRUE(p.ok);
    EXPECT_EQ(p.version, tag.substr(0, 31));
}

// --- automatic installs -----------------------------------------------------

TEST(OtaAutoInstall, OnlyAutomaticChecksOfNewerReleasesWithAutoUpdateOn)
{
    struct Case {
        bool automatic;
        const char *latest;
        bool enabled;
        bool installs;
    } cases[] = {
        {true, "v2.0.0", true, true},   {false, "v2.0.0", true, false},
        {true, "v1.9.0", true, false},  {true, "v1.8.0", true, false},
        {true, "v2.0.0", false, false}, {false, "v2.0.0", false, false},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(ota_should_auto_install(c.automatic, "v1.9.0", false, c.enabled, c.latest, ""),
                  c.installs)
            << c.automatic << " " << c.latest << " " << c.enabled;
    }
}

// A release this frame rolled back from is left for the owner to install
TEST(OtaAutoInstall, SkipsTheVersionThisFrameRolledBackFrom)
{
    EXPECT_FALSE(ota_should_auto_install(true, "v1.9.0", false, true, "v2.0.0", "v2.0.0"));
    EXPECT_FALSE(ota_should_auto_install(true, "v1.9.0", false, true, "v2.0.0", "2.0.0"));
    // A later release is installed again
    EXPECT_TRUE(ota_should_auto_install(true, "v1.9.0", false, true, "v2.0.1", "v2.0.0"));
}

// A dev build counts as older than every release, so with auto update on a
// test build was replaced by the latest release at its first boot. It stays;
// the owner can still install the release from the web UI or Home Assistant.
TEST(OtaAutoInstall, NeverReplacesADevelopmentBuild)
{
    EXPECT_FALSE(ota_should_auto_install(true, "dev-c0f1925", false, true, "v2.21.0", ""));
    EXPECT_FALSE(ota_should_auto_install(true, "dev-c0f1925-dirty", false, true, "v2.21.0", ""));
    // A release named with a "dev" in it is still a release
    EXPECT_TRUE(ota_should_auto_install(true, "v2.20.0-devfix", false, true, "v2.21.0", ""));
}

TEST(VersionIsDev, NamesOnlyDevelopmentBuilds)
{
    EXPECT_TRUE(version_is_dev("dev-c0f1925"));
    EXPECT_FALSE(version_is_dev("v2.21.0"));
    EXPECT_FALSE(version_is_dev("2.21.0"));
    EXPECT_FALSE(version_is_dev("v2.21.0-dev"));
    EXPECT_FALSE(version_is_dev(""));
}

TEST(OtaChannel, DevManifestSelectsOnlyTheBoardsApp)
{
    const auto parse = [](std::string name, std::string path, int offset, size_t cap = 256) {
        std::string json = R"({"version":")" + name +
                           R"(","builds":[{"parts":[)"
                           R"({"path":"bootloader.bin","offset":0},{"path":")" +
                           path + R"(","offset":)" + std::to_string(offset) + "}]}]}";
        char version[32], url[256];
        bool ok = ota_dev_parse(json.c_str(), "ee02", version, sizeof(version), url, cap);
        if (ok) {
            EXPECT_EQ(version, name);
            EXPECT_STREQ(url, OTA_PAGES_URL "ee02/photoframe-firmware-ee02-dev-app.bin");
        }
        return ok;
    };
    const char *app = "photoframe-firmware-ee02-dev-app.bin";
    EXPECT_TRUE(parse("dev-17911d4", app, 131072));
    EXPECT_TRUE(parse("v2.27.0", app, 131072));
    EXPECT_FALSE(parse("dev-17911d4", app, 0));
    EXPECT_FALSE(parse("dev-17911d4", app, 131072, 8));
    EXPECT_FALSE(parse("dev-17911d4", "photoframe-firmware-ee04-dev-app.bin", 131072));
    EXPECT_FALSE(parse("dev-17911d4", "photoframe-firmware-ee02-merged.bin", 131072));
    EXPECT_FALSE(parse("dev-17911d4", "https://other/app.bin", 131072));
    for (auto v :
         {"", "dev-", "dev-unknown", "v1.2.", "v1.2.3abc", "dev-012345678901234567890123456789"}) {
        EXPECT_FALSE(parse(v, app, 131072));
    }
}

TEST(OtaChannel, DevUsesIdentityAndOnlyExplicitOptInMayAutoInstallIt)
{
    EXPECT_TRUE(ota_update_available(true, "v2.26.0", "dev-0000001"));
    EXPECT_TRUE(ota_update_available(true, "dev-fffffff", "dev-0000001"));
    EXPECT_FALSE(ota_update_available(true, "dev-0000001", "dev-0000001"));
    EXPECT_FALSE(ota_update_available(false, "v2.26.0", "dev-fffffff"));
    EXPECT_FALSE(ota_update_available(true, "dev-fffffff", ""));
    EXPECT_TRUE(ota_update_available(false, "dev-fffffff", "v2.26.0"));
    EXPECT_TRUE(ota_should_auto_install(true, "dev-fffffff", true, true, "dev-0000001", ""));
    EXPECT_FALSE(ota_should_auto_install(false, "dev-fffffff", true, true, "dev-0000001", ""));
    EXPECT_FALSE(
        ota_should_auto_install(true, "v2.26.0", true, true, "dev-0000001", "dev-0000001"));
}

TEST(OtaChannel, DevRollbackSurvivesAStableOrDifferentDevBoot)
{
    EXPECT_FALSE(ota_rolled_back_is_stale("v2.26.0", "dev-aaaaaaa"));
    EXPECT_FALSE(ota_rolled_back_is_stale("dev-fffffff", "dev-aaaaaaa"));
}

TEST(OtaAutoInstall, BatteryVoltageGuard)
{
    const int lipo = OTA_AUTO_MIN_BATTERY_MV;
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(lipo, lipo));
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(4200, lipo));
    EXPECT_FALSE(ota_battery_voltage_allows_auto_update(lipo - 1, lipo));
    EXPECT_FALSE(ota_battery_voltage_allows_auto_update(0, lipo));
    // Four nearly empty NiMH cells read above a full LiPo
    EXPECT_FALSE(ota_battery_voltage_allows_auto_update(4400, 4840));
    // No reading: not held back
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(-1, lipo));
}

TEST(OtaAutoInstall, RolledBackVersionIsForgottenOnceRunningNewer)
{
    EXPECT_FALSE(ota_rolled_back_is_stale("v2.0.0", "v2.1.0"));
    // Running it again proves nothing until it is healthy
    EXPECT_FALSE(ota_rolled_back_is_stale("v2.1.0", "v2.1.0"));
    EXPECT_TRUE(ota_rolled_back_is_stale("v2.2.0", "v2.1.0"));
    // A dev build is older than any release
    EXPECT_FALSE(ota_rolled_back_is_stale("dev-abc123", "v2.1.0"));
}

// --- trial after an update ----------------------------------------------------

bool g_invalid_partition = false;
int g_invalid_queries = 0;

bool HasInvalidPartition()
{
    g_invalid_queries++;
    return g_invalid_partition;
}

struct Trial {
    const char *running_label;
    const char *current;
    bool invalid_partition;
    bool crash;
    uint8_t crashes_before;
    bool ran = false;
};

// The trial in these tests: ota_0 running v2.0.0 installed v2.1.0
ota_trial_action_t Decide(const Trial &t, uint8_t *crashes_after = nullptr, int *queries = nullptr)
{
    g_invalid_partition = t.invalid_partition;
    g_invalid_queries = 0;
    uint8_t crashes = t.crashes_before;
    ota_trial_action_t a = ota_trial_decide(t.running_label, t.current, "ota_0", "v2.0.0", "v2.1.0",
                                            HasInvalidPartition, t.ran, t.crash, &crashes);
    if (crashes_after) {
        *crashes_after = crashes;
    }
    if (queries) {
        *queries = g_invalid_queries;
    }
    return a;
}

TEST(OtaTrial, BootloaderRollbackIsRecognized)
{
    int queries = 0;
    EXPECT_EQ(Decide({"ota_0", "v2.0.0", true, false, 0}, nullptr, &queries),
              OTA_TRIAL_ROLLED_BACK);
    EXPECT_EQ(queries, 1);
}

// The bootloader's record of reverting can be lost (a power loss while it
// rewrites otadata), the trial firmware's own mark of having run can't
TEST(OtaTrial, BackFromATrialThatRanIsARollback)
{
    int queries = 0;
    EXPECT_EQ(Decide({"ota_0", "v2.0.0", false, true, 1, true}, nullptr, &queries),
              OTA_TRIAL_ROLLED_BACK);
    EXPECT_EQ(queries, 0);
}

// Back on the old partition and version without an invalid partition: the
// same firmware flashed by hand, not a rollback
TEST(OtaTrial, ReflashedOriginalDropsTheTrial)
{
    EXPECT_EQ(Decide({"ota_0", "v2.0.0", false, false, 0}), OTA_TRIAL_DROP);
}

TEST(OtaTrial, AnythingElseOnTheOldPartitionDropsTheTrial)
{
    int queries = 0;
    EXPECT_EQ(Decide({"ota_0", "v1.9.0", true, true, 2}, nullptr, &queries), OTA_TRIAL_DROP);
    // The partition table is only asked when back where the update started
    EXPECT_EQ(queries, 0);
}

TEST(OtaTrial, OtherVersionOnTheNewPartitionDropsTheTrial)
{
    EXPECT_EQ(Decide({"ota_1", "v2.2.0", false, true, 2}), OTA_TRIAL_DROP);
    EXPECT_EQ(Decide({"ota_1", "dev-123", false, false, 0}), OTA_TRIAL_DROP);
}

TEST(OtaTrial, CrashesAreCountedUntilTheLimit)
{
    uint8_t after = 0;
    // A clean restart or deep-sleep wake doesn't count
    EXPECT_EQ(Decide({"ota_1", "v2.1.0", false, false, 1}, &after), OTA_TRIAL_CONTINUE);
    EXPECT_EQ(after, 1);
    // "2.1.0" and "v2.1.0" are the same version
    EXPECT_EQ(Decide({"ota_1", "2.1.0", false, true, 0}, &after), OTA_TRIAL_CONTINUE);
    EXPECT_EQ(after, 1);
    for (uint8_t before = 0; before + 1 < OTA_TRIAL_MAX_CRASHES; before++) {
        EXPECT_EQ(Decide({"ota_1", "v2.1.0", false, true, before}, &after), OTA_TRIAL_CONTINUE);
        EXPECT_EQ(after, before + 1);
    }
    EXPECT_EQ(Decide({"ota_1", "v2.1.0", false, true, OTA_TRIAL_MAX_CRASHES - 1}, &after),
              OTA_TRIAL_ROLL_BACK);
    EXPECT_EQ(after, OTA_TRIAL_MAX_CRASHES);
}

// A count already at or past the limit (from a boot that couldn't switch
// back) still asks for the rollback, and the counter never wraps
TEST(OtaTrial, CountAtTheLimitRollsBackWithoutWrapping)
{
    uint8_t after = 0;
    EXPECT_EQ(Decide({"ota_1", "v2.1.0", false, false, OTA_TRIAL_MAX_CRASHES}, &after),
              OTA_TRIAL_ROLL_BACK);
    EXPECT_EQ(Decide({"ota_1", "v2.1.0", false, true, 255}, &after), OTA_TRIAL_ROLL_BACK);
    EXPECT_EQ(after, 255);
}

}  // namespace

// A requested check (/api/ota/check, an install from Home Assistant) against
// a fake frame: running_for is how many more seconds the frame's own check
// (boot, wake or daily) runs, and own_check_takes how long a check started
// by the request takes.
namespace
{

struct FakeFrame {
    int running_for = 0;
    bool last_failed = false;
    bool start_refused = false;  // an install under way
    int own_check_takes = 3;
    bool own_check_fails = false;
    int starts = 0;
    int waited = 0;
    bool ends_before_join = false;  // the running check, after a refused start
    bool joined = false;
};

ota_check_ops_t FakeOps(FakeFrame &f)
{
    ota_check_ops_t ops = {};
    ops.checking = [](void *ctx) { return static_cast<FakeFrame *>(ctx)->running_for > 0; };
    ops.failed = [](void *ctx) { return static_cast<FakeFrame *>(ctx)->last_failed; };
    ops.start = [](void *ctx) {
        auto *f = static_cast<FakeFrame *>(ctx);
        if (f->start_refused) {
            return false;
        }
        f->starts++;
        f->running_for = f->own_check_takes;
        f->last_failed = f->own_check_fails;
        return true;
    };
    ops.wait_1s = [](void *ctx) {
        auto *f = static_cast<FakeFrame *>(ctx);
        f->waited++;
        if (f->running_for > 0) {
            f->running_for--;
        }
    };
    ops.join = [](void *ctx) {
        auto *f = static_cast<FakeFrame *>(ctx);
        if (f->ends_before_join) {
            f->start_refused = false;
        }
        f->joined = f->running_for > 0;
        return f->joined;
    };
    ops.ctx = &f;
    return ops;
}

ota_check_result_t RequestCheck(FakeFrame &f, int timeout_s)
{
    ota_check_ops_t ops = FakeOps(f);
    return ota_check_and_wait(&ops, timeout_s);
}

}  // namespace

TEST(OtaCheckAndWait, IdleFrameChecksAndWaitsForTheAnswer)
{
    FakeFrame f;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_DONE);
    EXPECT_EQ(f.starts, 1);
    EXPECT_EQ(f.waited, 3);
}

// Was refused at once with "Failed to check for updates": what Home
// Assistant showed for an install sent to a frame that had just woken
TEST(OtaCheckAndWait, CheckAlreadyRunningAnswersInstead)
{
    FakeFrame f;
    f.running_for = 3;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_DONE);
    EXPECT_EQ(f.starts, 0) << "its answer is used, not a second request to GitHub";
    EXPECT_EQ(f.waited, 3);
}

TEST(OtaCheckAndWait, RunningCheckThatFailsIsTriedAgain)
{
    FakeFrame f;
    f.running_for = 2;
    f.last_failed = true;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_DONE);
    EXPECT_EQ(f.starts, 1);
    EXPECT_EQ(f.waited, 2 + 3);
}

TEST(OtaCheckAndWait, RunningCheckEndingOnTheLastSecondStillAnswers)
{
    FakeFrame f;
    f.running_for = 30;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_DONE);
    EXPECT_EQ(f.starts, 0);
}

// Must not start another check with no time left to wait for it, and report
// whatever update_available happened to hold
TEST(OtaCheckAndWait, RunningCheckOutlastingTheTimeoutTimesOut)
{
    FakeFrame f;
    f.running_for = 31;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_TIMED_OUT);
    EXPECT_EQ(f.starts, 0);
    EXPECT_EQ(f.waited, 30);
}

TEST(OtaCheckAndWait, TheTimeoutCoversBothWaits)
{
    FakeFrame f;
    f.running_for = 20;
    f.last_failed = true;
    f.own_check_takes = 15;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_TIMED_OUT);
    EXPECT_EQ(f.starts, 1);
    EXPECT_EQ(f.waited, 30);
}

TEST(OtaCheckAndWait, OwnCheckTooSlowTimesOut)
{
    FakeFrame f;
    f.own_check_takes = 40;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_TIMED_OUT);
}

TEST(OtaCheckAndWait, OwnCheckFailingIsStillAnAnswer)
{
    // The caller reads the failure from the frame's state, as before
    FakeFrame f;
    f.own_check_fails = true;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_DONE);
    EXPECT_EQ(f.starts, 1);
}

TEST(OtaCheckAndWait, InstallUnderWayIsNotStarted)
{
    FakeFrame f;
    f.start_refused = true;
    EXPECT_EQ(RequestCheck(f, 30), OTA_CHECK_NOT_STARTED);
    EXPECT_EQ(f.waited, 0);
}

TEST(OtaCheckAndWait, NoTimeLeftStillTriesAnIdleFrame)
{
    FakeFrame f;
    EXPECT_EQ(RequestCheck(f, 0), OTA_CHECK_TIMED_OUT);
    EXPECT_EQ(f.starts, 1);
}

namespace
{

bool BootCheck(FakeFrame &f)
{
    ota_check_ops_t ops = FakeOps(f);
    return ota_check_automatic(&ops);
}

}  // namespace

TEST(OtaBootCheck, IdleFrameStartsItsOwn)
{
    FakeFrame f;
    EXPECT_TRUE(BootCheck(f));
    EXPECT_EQ(f.starts, 1);
    EXPECT_FALSE(f.joined);
}

// A "Check" pressed as the frame woke made the boot skip its own, so a frame set
// to update by itself only showed the release
TEST(OtaBootCheck, JoinsTheOwnersCheck)
{
    FakeFrame f;
    f.running_for = 4;
    f.start_refused = true;
    EXPECT_TRUE(BootCheck(f));
    EXPECT_TRUE(f.joined);
    EXPECT_EQ(f.starts, 0) << "one request to GitHub is enough";
}

TEST(OtaBootCheck, StartsItsOwnWhenTheOwnersJustEnded)
{
    FakeFrame f;
    f.start_refused = true;
    f.ends_before_join = true;
    EXPECT_TRUE(BootCheck(f));
    EXPECT_FALSE(f.joined);
    EXPECT_EQ(f.starts, 1);
}

TEST(OtaBootCheck, LeavesAnInstallAlone)
{
    FakeFrame f;
    f.start_refused = true;
    EXPECT_FALSE(BootCheck(f));
    EXPECT_FALSE(f.joined);
    EXPECT_EQ(f.starts, 0);
}

TEST(OtaCheckRetry, TriesTwiceMoreSoonAfterAQuickFailure)
{
    EXPECT_EQ(ota_check_retry_sec(1, 2), 1);
    EXPECT_EQ(ota_check_retry_sec(2, 5), 3);
    EXPECT_EQ(ota_check_retry_sec(3, 7), 0);
    EXPECT_EQ(ota_check_retry_sec(0, 0), 0);
}

// A scheduled wake waits 20 s for the check, and a try can take 10 s to time out
TEST(OtaCheckRetry, GivesUpOnceTheTimeIsGone)
{
    EXPECT_EQ(ota_check_retry_sec(1, 5), 1);
    EXPECT_EQ(ota_check_retry_sec(1, 6), 0);
    EXPECT_EQ(ota_check_retry_sec(2, 10), 0);
}

// --- Firmware uploaded from the web UI (#181) ---

namespace
{

// The start of an app image: image header, segment header, esp_app_desc_t
std::vector<uint8_t> AppImage(const char *project = "esp32-photoframe",
                              const char *version = "v2.24.0")
{
    std::vector<uint8_t> image(4096, 0);
    image[0] = 0xE9;
    const uint32_t magic = 0xABCD5432;
    memcpy(&image[32], &magic, 4);  // little-endian, like the target
    strncpy(reinterpret_cast<char *>(&image[48]), version, 32);
    strncpy(reinterpret_cast<char *>(&image[80]), project, 32);
    return image;
}

ota_upload_image_t Check(const std::vector<uint8_t> &image, std::string *version = nullptr,
                         size_t len = 0)
{
    char v[32] = "unset";
    ota_upload_image_t r = ota_upload_check_header(image.data(), len ? len : image.size(),
                                                   "esp32-photoframe", v, sizeof(v));
    if (version) {
        *version = v;
    }
    return r;
}

std::string Scan(const std::string &data, size_t piece)
{
    ota_board_scan_t scan;
    ota_board_scan_init(&scan);
    for (size_t i = 0; i < data.size(); i += piece) {
        ota_board_scan_feed(&scan, reinterpret_cast<const uint8_t *>(data.data()) + i,
                            std::min(piece, data.size() - i));
    }
    return scan.board;
}

}  // namespace

TEST(OtaUpload, AcceptsThisProjectsAppImageAndReadsItsVersion)
{
    std::string version;
    EXPECT_EQ(Check(AppImage(), &version), OTA_UPLOAD_IMAGE_OK);
    EXPECT_EQ(version, "v2.24.0");
}

TEST(OtaUpload, RefusesTheMergedImage)
{
    // The merged file starts with the bootloader: an image, but no app description
    auto merged = AppImage();
    memset(&merged[32], 0x50, 4);
    EXPECT_EQ(Check(merged), OTA_UPLOAD_IMAGE_NOT_APP);
}

TEST(OtaUpload, RefusesWhatIsNotAnImage)
{
    auto png = AppImage();
    png[0] = 0x89;
    EXPECT_EQ(Check(png), OTA_UPLOAD_IMAGE_NOT_APP);
    EXPECT_EQ(Check(AppImage(), nullptr, OTA_UPLOAD_HEADER_LEN - 1), OTA_UPLOAD_IMAGE_NOT_APP);
}

TEST(OtaUpload, RefusesAnotherProjectsFirmware)
{
    EXPECT_EQ(Check(AppImage("esphome")), OTA_UPLOAD_IMAGE_OTHER_PROJECT);
    // A longer name that only starts the same
    EXPECT_EQ(Check(AppImage("esp32-photoframe-x")), OTA_UPLOAD_IMAGE_OTHER_PROJECT);
}

TEST(OtaUpload, AFullLengthVersionIsCutToFit)
{
    std::string version;
    EXPECT_EQ(Check(AppImage("esp32-photoframe", "0123456789abcdef0123456789abcdefXX"), &version),
              OTA_UPLOAD_IMAGE_OK);
    EXPECT_EQ(version, "0123456789abcdef0123456789abcde");
}

TEST(OtaUpload, FindsTheBoardMarkerInPiecesOfAnySize)
{
    std::string image = std::string("\xE9junk PHOTO", 11) + '\0' + "more" +
                        std::string(OTA_BOARD_MARKER) + '\0' +  // the scanner's own constant
                        "x" OTA_BOARD_MARKER "seeedstudio_xiao_ee04" + '\0' + "tail";
    for (size_t piece : {1, 2, 3, 7, 64, 4096}) {
        EXPECT_EQ(Scan(image, piece), "seeedstudio_xiao_ee04") << piece;
    }
}

TEST(OtaUpload, AMarkerRestartsAfterAPartialMatch)
{
    EXPECT_EQ(Scan("PHOTOFRAPHOTOFRAME_BOARD:m5stack_m5paper_v11", 5), "");  // no terminator yet
    EXPECT_EQ(Scan(std::string("PHOTOFRAPHOTOFRAME_BOARD:m5stack_m5paper_v11") + '\0', 5),
              "m5stack_m5paper_v11");
}

TEST(OtaUpload, ImageWithoutAMarkerHasNoBoard)
{
    EXPECT_EQ(Scan(std::string(1000, 'A'), 100), "");
    // A name too long for a board is not taken
    EXPECT_EQ(Scan(std::string(OTA_BOARD_MARKER) + std::string(100, 'b') + '\0', 9), "");
}

TEST(OtaUpload, OnlyThisBoardsOrAnUnmarkedFirmwareIsInstalled)
{
    EXPECT_TRUE(ota_upload_board_ok("seeedstudio_xiao_ee04", "seeedstudio_xiao_ee04"));
    EXPECT_TRUE(ota_upload_board_ok("", "seeedstudio_xiao_ee04"));  // built before the marker
    EXPECT_FALSE(ota_upload_board_ok("seeedstudio_xiao_ee03", "seeedstudio_xiao_ee04"));
}
