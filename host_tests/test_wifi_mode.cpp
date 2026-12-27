// wifi_mode.c: the standalone-hotspot decisions (#90) and the hotspot
// password generator.

#include <gtest/gtest.h>

#include <cstring>
#include <set>
#include <string>

extern "C" {
#include "wifi_mode.h"
}

namespace
{

TEST(WifiModeTest, NamesRoundTrip)
{
    for (wifi_op_mode_t mode : {WIFI_OP_MODE_STA, WIFI_OP_MODE_HOTSPOT}) {
        wifi_op_mode_t parsed;
        ASSERT_TRUE(wifi_mode_parse(wifi_mode_name(mode), &parsed));
        EXPECT_EQ(parsed, mode);
    }
    EXPECT_STREQ(wifi_mode_name(WIFI_OP_MODE_STA), "sta");
    EXPECT_STREQ(wifi_mode_name(WIFI_OP_MODE_HOTSPOT), "hotspot");
}

TEST(WifiModeTest, ParseRejectsAnythingElse)
{
    wifi_op_mode_t mode = WIFI_OP_MODE_STA;
    for (const char *name : {"", "ap", "AP", "Hotspot", "station", "hotspot "}) {
        EXPECT_FALSE(wifi_mode_parse(name, &mode)) << name;
    }
    EXPECT_FALSE(wifi_mode_parse(nullptr, &mode));
    EXPECT_EQ(mode, WIFI_OP_MODE_STA);
}

TEST(WifiModeTest, HotspotRotatesFromStorage)
{
    EXPECT_EQ(wifi_mode_rotation(ROTATION_MODE_URL, WIFI_OP_MODE_HOTSPOT), ROTATION_MODE_STORAGE);
    EXPECT_EQ(wifi_mode_rotation(ROTATION_MODE_STORAGE, WIFI_OP_MODE_HOTSPOT),
              ROTATION_MODE_STORAGE);
    EXPECT_EQ(wifi_mode_rotation(ROTATION_MODE_URL, WIFI_OP_MODE_STA), ROTATION_MODE_URL);
    EXPECT_EQ(wifi_mode_rotation(ROTATION_MODE_STORAGE, WIFI_OP_MODE_STA), ROTATION_MODE_STORAGE);
}

wifi_wake_needs_t Needs(int bits)
{
    return {
        .url_rotation = (bits & 1) != 0,
        .home_assistant = (bits & 2) != 0,
        .status_report = (bits & 4) != 0,
        .update_check = (bits & 8) != 0,
        .clock_sync = (bits & 16) != 0,
    };
}

// Only a rotation from storage that nothing else needs the network for leaves
// WiFi off
TEST(WifiModeTest, WakesJoinWifiForTheFirstOfTheirNeeds)
{
    const wifi_wake_reason_t reasons[] = {WIFI_WAKE_URL_ROTATION, WIFI_WAKE_HOME_ASSISTANT,
                                          WIFI_WAKE_STATUS_REPORT, WIFI_WAKE_UPDATE_CHECK,
                                          WIFI_WAKE_CLOCK_SYNC};
    EXPECT_EQ(wifi_mode_wake_reason(WIFI_OP_MODE_STA, true, Needs(0)), WIFI_WAKE_OFF);
    for (int bits = 1; bits < 32; bits++) {
        EXPECT_EQ(wifi_mode_wake_reason(WIFI_OP_MODE_STA, true, Needs(bits)),
                  reasons[__builtin_ctz(bits)])
            << bits;
    }
}

TEST(WifiModeTest, WakesWithoutANetworkToJoinLeaveWifiOff)
{
    for (int bits = 0; bits < 32; bits++) {
        EXPECT_EQ(wifi_mode_wake_reason(WIFI_OP_MODE_HOTSPOT, true, Needs(bits)), WIFI_WAKE_OFF);
        EXPECT_EQ(wifi_mode_wake_reason(WIFI_OP_MODE_STA, false, Needs(bits)), WIFI_WAKE_OFF);
    }
}

TEST(WifiModeTest, ARejectedPasswordIsShownOnceWhereNoPictureFollows)
{
    EXPECT_TRUE(wifi_mode_wake_shows_rejected(WIFI_WAKE_URL_ROTATION, true, false));
    EXPECT_FALSE(wifi_mode_wake_shows_rejected(WIFI_WAKE_URL_ROTATION, true, true));
    EXPECT_FALSE(wifi_mode_wake_shows_rejected(WIFI_WAKE_URL_ROTATION, false, false));
    for (auto reason : {WIFI_WAKE_OFF, WIFI_WAKE_HOME_ASSISTANT, WIFI_WAKE_STATUS_REPORT,
                        WIFI_WAKE_UPDATE_CHECK, WIFI_WAKE_CLOCK_SYNC}) {
        EXPECT_FALSE(wifi_mode_wake_shows_rejected(reason, true, false));
    }
}

TEST(WifiModeTest, EveryWakeReasonHasAName)
{
    for (int reason = WIFI_WAKE_OFF; reason <= WIFI_WAKE_CLOCK_SYNC; reason++) {
        EXPECT_STRNE(wifi_mode_wake_reason_name((wifi_wake_reason_t) reason), "");
    }
}

// The saved Home Assistant is out of reach from the hotspot: no wake brings
// WiFi up for it and no display change tries to notify it
TEST(WifiModeTest, HomeAssistantOnlyFromANetwork)
{
    EXPECT_TRUE(wifi_mode_ha_usable(WIFI_OP_MODE_STA, "http://ha.local:8123"));
    EXPECT_FALSE(wifi_mode_ha_usable(WIFI_OP_MODE_HOTSPOT, "http://ha.local:8123"));
    EXPECT_FALSE(wifi_mode_ha_usable(WIFI_OP_MODE_STA, ""));
    EXPECT_FALSE(wifi_mode_ha_usable(WIFI_OP_MODE_STA, nullptr));
}

TEST(WifiModeTest, LeavingTheHotspotUsesTheTypedPassword)
{
    EXPECT_STREQ(wifi_mode_sta_password("Home", "typed", "Home", "saved"), "typed");
    EXPECT_STREQ(wifi_mode_sta_password("Other", "typed", "Home", "saved"), "typed");
}

// The network the frame was on before keeps its password: a hotspot frame
// goes back to it without the password being typed again
TEST(WifiModeTest, NoPasswordTypedUsesTheSavedNetworksOnly)
{
    EXPECT_STREQ(wifi_mode_sta_password("Home", "", "Home", "saved"), "saved");
    EXPECT_STREQ(wifi_mode_sta_password("Home", nullptr, "Home", "saved"), "saved");
    EXPECT_STREQ(wifi_mode_sta_password("Other", "", "Home", "saved"), "");
    EXPECT_STREQ(wifi_mode_sta_password("Home", "", "", ""), "");
}

TEST(WifiModeTest, OnlyAHotspotFrameTakesTheBrowsersClock)
{
    const time_t dec_2026 = 1796083200;  // 2026-12-01T00:00:00Z
    EXPECT_TRUE(wifi_mode_clock_settable(WIFI_OP_MODE_HOTSPOT, dec_2026));
    EXPECT_FALSE(wifi_mode_clock_settable(WIFI_OP_MODE_STA, dec_2026));
}

TEST(WifiModeTest, ClockRefusesATimeBefore2024)
{
    EXPECT_FALSE(wifi_mode_clock_settable(WIFI_OP_MODE_HOTSPOT, 0));
    EXPECT_FALSE(wifi_mode_clock_settable(WIFI_OP_MODE_HOTSPOT, 1704067199));
    EXPECT_TRUE(wifi_mode_clock_settable(WIFI_OP_MODE_HOTSPOT, 1704067200));
}

uint32_t counter_value;
uint32_t counter()
{
    return counter_value++;
}

static int shows;
static void show()
{
    ++shows;
}

TEST(WifiModeTest, HotspotQrShowsOnlyAPasswordNoPhoneKnows)
{
    shows = 0;
    EXPECT_FALSE(wifi_mode_show_hotspot_qr(false, false, false, show));
    EXPECT_EQ(shows, 0);
    EXPECT_TRUE(wifi_mode_show_hotspot_qr(true, false, false, show));
    EXPECT_EQ(shows, 1);
}

// Pending until the session's sleep puts the picture back: a restart with the
// QR still on the panel (or one that failed to draw) shows it again
TEST(WifiModeTest, HotspotQrStaysPendingThroughARestart)
{
    shows = 0;
    EXPECT_TRUE(wifi_mode_show_hotspot_qr(false, true, false, show));
    EXPECT_TRUE(wifi_mode_show_hotspot_qr(false, true, false, show));
    EXPECT_EQ(shows, 2);
}

// A picture that can't come back (no storage that outlives a restart) stays
// on the panel unless no phone could know the password
TEST(WifiModeTest, HotspotQrKeepsAPictureThatCouldNotComeBack)
{
    shows = 0;
    EXPECT_FALSE(wifi_mode_show_hotspot_qr(false, true, true, show));
    EXPECT_EQ(shows, 0);
    EXPECT_TRUE(wifi_mode_show_hotspot_qr(true, false, true, show));
    EXPECT_EQ(shows, 1);
}

// With storage, the sleep puts a picture back (the last, or the next if its
// file is gone): a switch from the web UI always shows the QR. Without, the
// picture on the panel is the only copy.
TEST(WifiModeTest, OnlyAFrameWithoutStorageLosesItsPicture)
{
    EXPECT_FALSE(wifi_mode_would_lose_picture(true));
    EXPECT_TRUE(wifi_mode_would_lose_picture(false));
}

// Says how to reach the hotspot once, right after setup; a join QR wins
TEST(WifiModeTest, HotspotSetupCompleteShowsOnceAfterSetup)
{
    EXPECT_TRUE(wifi_mode_show_hotspot_setup_complete(true, false));
    EXPECT_FALSE(wifi_mode_show_hotspot_setup_complete(true, true));
    EXPECT_FALSE(wifi_mode_show_hotspot_setup_complete(false, false));
}

TEST(WifiModeTest, OnlyAFrameOnANetworkSyncsTimeAndChecksUpdates)
{
    EXPECT_TRUE(wifi_mode_has_network(WIFI_OP_MODE_STA));
    EXPECT_FALSE(wifi_mode_has_network(WIFI_OP_MODE_HOTSPOT));
}

TEST(WifiModeTest, PasswordUsesTheAlphabetAndIsTerminated)
{
    counter_value = 0;
    char out[SETUP_AP_PASSWORD_LEN + 2];
    memset(out, 'X', sizeof(out));
    wifi_mode_make_password(out, SETUP_AP_PASSWORD_LEN, counter);
    EXPECT_EQ(strlen(out), (size_t) SETUP_AP_PASSWORD_LEN);
    const std::string alphabet = SETUP_AP_PASSWORD_ALPHABET;
    for (int i = 0; i < SETUP_AP_PASSWORD_LEN; i++) {
        EXPECT_NE(alphabet.find(out[i]), std::string::npos) << out[i];
        // Consecutive draws map to consecutive characters
        EXPECT_EQ(out[i], alphabet[i % alphabet.size()]);
    }
    EXPECT_EQ(out[SETUP_AP_PASSWORD_LEN + 1], 'X');
}

uint32_t high_then_low_calls;
uint32_t high_then_low()
{
    // The top of the range is redrawn, so every character stays equally likely
    return high_then_low_calls++ % 2 == 0 ? UINT32_MAX : 5;
}

TEST(WifiModeTest, PasswordRedrawsTheTopOfTheRange)
{
    high_then_low_calls = 0;
    char out[2];
    wifi_mode_make_password(out, 1, high_then_low);
    EXPECT_EQ(high_then_low_calls, 2u);
    EXPECT_EQ(out[0], SETUP_AP_PASSWORD_ALPHABET[5]);
}

TEST(WifiModeTest, AlphabetLeavesOutLookAlikes)
{
    const std::string alphabet = SETUP_AP_PASSWORD_ALPHABET;
    for (char c : std::string("01ilo")) {
        EXPECT_EQ(alphabet.find(c), std::string::npos) << c;
    }
    EXPECT_EQ(std::set<char>(alphabet.begin(), alphabet.end()).size(), alphabet.size());
}

}  // namespace

// A dual-band scan collects its networks channel by channel
TEST(WifiScanSlot, KeepsTheStrongestOfEachNetwork)
{
    wifi_scan_entry_t list[2] = {{"Home", -60}, {"Cafe", -80}};
    auto slot = [&](int count, int max, const char *ssid, int8_t rssi) {
        return wifi_mode_scan_slot(list, count, max, (const uint8_t *) ssid, rssi);
    };
    EXPECT_EQ(slot(0, 2, "Home", -60), 0);
    EXPECT_EQ(slot(1, 2, "Cafe", -80), 1);
    EXPECT_EQ(slot(2, 3, "Home", -50), 0);
    EXPECT_EQ(slot(2, 3, "Home", -70), -1);
    // Full: only a stronger network pushes out the weakest
    EXPECT_EQ(slot(2, 2, "Shop", -70), 1);
    EXPECT_EQ(slot(2, 2, "Shop", -90), -1);
    EXPECT_EQ(slot(0, 0, "Home", -10), -1);
}
