// Small pure helpers the firmware's security and update decisions rest on.

#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "remote_config.h"
#include "url_util.h"
#include "version.h"
#include "wifi_qr.h"
}

// The image server's config push must not move the frame to another network,
// DNS server or clock source.
TEST(RemoteConfig, OwnerOnlyKeys)
{
    for (const char *key :
         {"wifi_ssid", "wifi_password", "ip_mode", "static_ip", "static_netmask", "static_gateway",
          "dns_server", "ntp_server", "bt_wake_gpio", "bt_wake_mode", "bt_wake_mac"}) {
        EXPECT_TRUE(remote_config_key_is_owner_only(key)) << key;
    }
    // The config is read with case-insensitive lookups, so case doesn't help
    EXPECT_TRUE(remote_config_key_is_owner_only("DNS_SERVER"));
    EXPECT_TRUE(remote_config_key_is_owner_only("Ntp_Server"));
    EXPECT_FALSE(remote_config_key_is_owner_only("ha_url"));
    EXPECT_FALSE(remote_config_key_is_owner_only("bt_wake_enabled"));
    // What the server manages, the image URL included
    for (const char *key : {"image_url", "rotate_cron", "display_orientation", "device_name",
                            "access_token", "wifi", "ha_url_extra", ""}) {
        EXPECT_FALSE(remote_config_key_is_owner_only(key)) << key;
    }
}

// The thumbnail fetch trusts the image server's pinned certificate only on
// that same server.
TEST(UrlUtil, SameServer)
{
    EXPECT_TRUE(url_same_server("https://srv:9607/image", "https://srv:9607/thumb/1"));
    EXPECT_TRUE(url_same_server("https://SRV/a", "https://srv?x=1"));
    EXPECT_FALSE(url_same_server("https://srv:9607/a", "https://srv:9608/a"));
    EXPECT_FALSE(url_same_server("http://srv/a", "https://srv/a"));
    EXPECT_FALSE(url_same_server("https://srv/a", "https://srv.evil.com/a"));
    EXPECT_FALSE(url_same_server("https://srv.evil.com/a", "https://srv/a"));
    EXPECT_FALSE(url_same_server("srv/a", "srv/a"));
}

TEST(Version, Compare)
{
    EXPECT_LT(version_compare("v2.20.1", "v2.21.0"), 0);
    EXPECT_GT(version_compare("2.21.0", "v2.20.9"), 0);
    EXPECT_EQ(version_compare("v2.21.0", "2.21.0"), 0);
    EXPECT_GT(version_compare("v2.10.0", "v2.9.9"), 0);  // numeric, not lexical
    EXPECT_GT(version_compare("v3.0.0", "v2.99.99"), 0);
    // A dev build is older than any release, so it is offered the release
    EXPECT_LT(version_compare("dev-09da6c5", "v2.0.0"), 0);
    EXPECT_GT(version_compare("v2.0.0", "dev-09da6c5"), 0);
}

// The setup screen's QR joins the password-protected setup hotspot.
TEST(WifiQr, Payload)
{
    char out[128];
    EXPECT_GT(wifi_qr_payload(out, sizeof(out), "PhotoFrame - 15790", "k7mp3xq9hd2w"), 0u);
    EXPECT_STREQ(out, "WIFI:T:WPA;S:PhotoFrame - 15790;P:k7mp3xq9hd2w;;");

    wifi_qr_payload(out, sizeof(out), "a;b,c", "p:\\\"q");
    EXPECT_STREQ(out, "WIFI:T:WPA;S:a\\;b\\,c;P:p\\:\\\\\\\"q;;");

    // Too small: nothing, rather than a truncated payload that joins nothing
    char small[20];
    EXPECT_EQ(wifi_qr_payload(small, sizeof(small), "PhotoFrame - 15790", "k7mp3xq9hd2w"), 0u);
    EXPECT_STREQ(small, "");
    // The longest real one fits the splash's buffer
    std::string ssid = "PhotoFrame - FFFFF", pw(12, 'z');
    EXPECT_GT(wifi_qr_payload(out, sizeof(out), ssid.c_str(), pw.c_str()), 0u);
}
