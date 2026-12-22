// The update decisions (ota_policy.c) against specs/ota/OtaPolicy.tla: every
// row of fixtures/ota_policy_table.txt is the spec's answer for one input, as
// TLC prints it (scripts/check_tla.sh). The model checker proves the update
// flow safe with the spec's answers, so the C must give the same ones.

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include "config.h"
#include "ha_integration.h"
#include "ota_policy.h"
#include "version.h"
}

namespace
{

// The spec's versions are numbers, 0 being a key NVS doesn't hold
std::string Version(int n)
{
    return n == 0 ? "" : "v2." + std::to_string(n) + ".0";
}

std::string Label(int slot)
{
    return "ota_" + std::to_string(slot);
}

bool Bool(const std::string &s)
{
    EXPECT_TRUE(s == "TRUE" || s == "FALSE") << s;
    return s == "TRUE";
}

std::vector<std::vector<std::string>> Rows()
{
    std::string path = __FILE__;
    path = path.substr(0, path.find_last_of('/')) + "/fixtures/ota_policy_table.txt";
    std::ifstream in(path);
    EXPECT_TRUE(in) << path;
    std::vector<std::vector<std::string>> rows;
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::vector<std::string> row;
        for (std::string w; words >> w;) {
            row.push_back(w);
        }
        rows.push_back(row);
    }
    return rows;
}

bool s_has_invalid;
bool HasInvalid(void)
{
    return s_has_invalid;
}

const std::map<std::string, ota_trial_action_t> kActions = {
    {"ROLLED_BACK", OTA_TRIAL_ROLLED_BACK},
    {"DROP", OTA_TRIAL_DROP},
    {"CONTINUE", OTA_TRIAL_CONTINUE},
    {"ROLL_BACK", OTA_TRIAL_ROLL_BACK},
};

TEST(OtaPolicySpec, SameCrashLimit)
{
    // OtaPolicy.tla's MaxCrashes; the table is made with it
    EXPECT_EQ(OTA_TRIAL_MAX_CRASHES, 3);
}

TEST(OtaPolicySpec, TableCoversEveryDecision)
{
    std::map<std::string, int> kinds;
    for (const auto &row : Rows()) {
        kinds[row[0]]++;
    }
    EXPECT_EQ(kinds["trial"], 3456);
    EXPECT_EQ(kinds["auto"], 144);
    EXPECT_EQ(kinds["channel"], 64);
    EXPECT_EQ(kinds["target"], 54);
    EXPECT_EQ(kinds["stale"], 9);
}

TEST(OtaPolicySpec, TrialDecideMatches)
{
    for (const auto &r : Rows()) {
        if (r[0] != "trial") {
            continue;
        }
        ASSERT_EQ(r.size(), 12u);
        const std::string running = Label(std::stoi(r[1]));
        const std::string current = Version(std::stoi(r[2]));
        const std::string from = Label(std::stoi(r[3]));
        const std::string from_version = Version(std::stoi(r[4]));
        const std::string version = Version(std::stoi(r[5]));
        s_has_invalid = Bool(r[6]);
        uint8_t crashes = (uint8_t) std::stoi(r[9]);

        ota_trial_action_t act =
            ota_trial_decide(running.c_str(), current.c_str(), from.c_str(), from_version.c_str(),
                             version.c_str(), HasInvalid, Bool(r[7]), Bool(r[8]), &crashes);

        std::string row;
        for (const auto &w : r) {
            row += w + " ";
        }
        EXPECT_EQ(act, kActions.at(r[10])) << row;
        EXPECT_EQ(crashes, std::stoi(r[11])) << row;
    }
}

TEST(OtaPolicySpec, ShouldAutoInstallMatches)
{
    for (const auto &r : Rows()) {
        if (r[0] != "auto") {
            continue;
        }
        ASSERT_EQ(r.size(), 7u);
        const std::string current = Version(std::stoi(r[2]));
        const std::string latest = Version(std::stoi(r[3]));
        const std::string rolled_back = Version(std::stoi(r[5]));
        EXPECT_EQ(ota_should_auto_install(Bool(r[1]), current.c_str(), false, Bool(r[4]),
                                          latest.c_str(), rolled_back.c_str()),
                  Bool(r[6]))
            << r[1] << " " << current << " " << latest << " " << r[4] << " " << rolled_back;
    }
}

TEST(OtaPolicySpec, InstallTargetMatches)
{
    const char *channels[] = {nullptr, "stable", "dev"};
    const char *versions[] = {nullptr, "v1.0.0", "v2.0.0"};
    for (const auto &r : Rows()) {
        if (r[0] != "target") {
            continue;
        }
        ASSERT_EQ(r.size(), 6u);
        const ota_target_t target = {channels[std::stoi(r[1])], versions[std::stoi(r[2])],
                                     static_cast<uint32_t>(std::stoi(r[3]))};
        EXPECT_EQ(ota_target_matches(&target, r[4] == "2", versions[1], 2), Bool(r[5]));
    }
}

TEST(OtaPolicySpec, QueuedInstallMatchesNotificationAndOffer)
{
    const char *channels[] = {"", "stable", "dev"};
    for (const auto &r : Rows()) {
        if (r[0] != "ha") {
            continue;
        }
        ASSERT_EQ(r.size(), 6u);
        std::string body = R"({"install_update":true)";
        if (r[1] != "0") {
            body += std::string(R"(,"install_channel":")") + channels[std::stoi(r[1])] + "\"";
        }
        if (r[2] != "0") {
            body += R"(,"install_version":"v)" + r[2] + "\"";
        }
        body += "}";
        const ota_channel_t channel = {channels[std::stoi(r[4])],
                                       static_cast<uint32_t>(std::stoi(r[3]))};
        const auto request = ha_parse_reply(body.c_str(), body.size(), channel, nullptr);
        const auto target = ota_request_target(&request);
        EXPECT_EQ(request.channel.generation && ota_target_matches(&target, r[4] == "2", "v1", 2),
                  Bool(r[5]))
            << body;
    }
}

TEST(OtaPolicySpec, ChannelDecisionsMatch)
{
    const char *versions[] = {"", "v1.0.0", "v2.0.0", "dev-fffffff", "dev-0000001"};
    for (const auto &r : Rows()) {
        if (r[0] != "channel") {
            continue;
        }
        ASSERT_EQ(r.size(), 8u);
        const bool dev = Bool(r[1]);
        const char *current = versions[std::stoi(r[2])];
        const char *latest = versions[std::stoi(r[3])];
        SCOPED_TRACE(::testing::Message() << dev << " " << current << " " << latest);
        EXPECT_EQ(ota_update_available(dev, current, latest), Bool(r[5]));
        EXPECT_EQ(
            ota_should_auto_install(true, current, dev, true, latest, Bool(r[4]) ? latest : ""),
            Bool(r[6]));
        EXPECT_EQ(ota_rolled_back_is_stale(current, latest), Bool(r[7]));
    }
}

TEST(OtaPolicySpec, RolledBackIsStaleMatches)
{
    for (const auto &r : Rows()) {
        if (r[0] != "stale") {
            continue;
        }
        ASSERT_EQ(r.size(), 4u);
        const std::string current = Version(std::stoi(r[1]));
        const std::string rolled_back = Version(std::stoi(r[2]));
        EXPECT_EQ(ota_rolled_back_is_stale(current.c_str(), rolled_back.c_str()), Bool(r[3]))
            << current << " " << rolled_back;
    }
}

}  // namespace
