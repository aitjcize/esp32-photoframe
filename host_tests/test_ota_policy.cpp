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
#include "ota_policy.h"
#include "version.h"
}

namespace
{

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
        int cmp;
        bool enabled;
        bool installs;
    } cases[] = {
        {true, -1, true, true}, {false, -1, true, false}, {true, 0, true, false},
        {true, 1, true, false}, {true, -1, false, false}, {false, -1, false, false},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(ota_should_auto_install(c.automatic, "v1.9.0", c.cmp, c.enabled, "v2.0.0", ""),
                  c.installs)
            << c.automatic << " " << c.cmp << " " << c.enabled;
    }
}

// A release this frame rolled back from is left for the owner to install
TEST(OtaAutoInstall, SkipsTheVersionThisFrameRolledBackFrom)
{
    EXPECT_FALSE(ota_should_auto_install(true, "v1.9.0", -1, true, "v2.0.0", "v2.0.0"));
    EXPECT_FALSE(ota_should_auto_install(true, "v1.9.0", -1, true, "v2.0.0", "2.0.0"));
    // A later release is installed again
    EXPECT_TRUE(ota_should_auto_install(true, "v1.9.0", -1, true, "v2.0.1", "v2.0.0"));
}

// A dev build counts as older than every release, so with auto update on a
// test build was replaced by the latest release at its first boot. It stays;
// the owner can still install the release from the web UI or Home Assistant.
TEST(OtaAutoInstall, NeverReplacesADevelopmentBuild)
{
    EXPECT_FALSE(ota_should_auto_install(true, "dev-c0f1925", -1, true, "v2.21.0", ""));
    EXPECT_FALSE(ota_should_auto_install(true, "dev-c0f1925-dirty", -1, true, "v2.21.0", ""));
    // A release named with a "dev" in it is still a release
    EXPECT_TRUE(ota_should_auto_install(true, "v2.20.0-devfix", -1, true, "v2.21.0", ""));
}

TEST(VersionIsDev, NamesOnlyDevelopmentBuilds)
{
    EXPECT_TRUE(version_is_dev("dev-c0f1925"));
    EXPECT_FALSE(version_is_dev("v2.21.0"));
    EXPECT_FALSE(version_is_dev("2.21.0"));
    EXPECT_FALSE(version_is_dev("v2.21.0-dev"));
    EXPECT_FALSE(version_is_dev(""));
}

TEST(OtaAutoInstall, BatteryVoltageGuard)
{
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(OTA_AUTO_MIN_BATTERY_MV));
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(4200));
    EXPECT_FALSE(ota_battery_voltage_allows_auto_update(OTA_AUTO_MIN_BATTERY_MV - 1));
    EXPECT_FALSE(ota_battery_voltage_allows_auto_update(0));
    // No reading: not held back
    EXPECT_TRUE(ota_battery_voltage_allows_auto_update(-1));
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
};

ota_check_result_t RequestCheck(FakeFrame &f, int timeout_s)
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
    ops.ctx = &f;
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
