#include <gtest/gtest.h>

extern "C" {
#include "request_guard.h"
}

static bool host_ok(const char *host)
{
    return request_guard_host_allowed(host, nullptr, 0);
}

static bool host_ok_named(const char *host)
{
    const char *own[] = {"living-room", "livingroom"};
    return request_guard_host_allowed(host, own, 2);
}

TEST(RequestGuardHost, AddressesAndLocalNames)
{
    EXPECT_TRUE(host_ok("192.168.0.125"));
    EXPECT_TRUE(host_ok("192.168.0.125:80"));
    EXPECT_TRUE(host_ok("[fe80::1]"));
    EXPECT_TRUE(host_ok("[fd0c::1]:8080"));
    EXPECT_TRUE(host_ok("photoframe"));
    EXPECT_TRUE(host_ok("PhotoFrame.local"));
    EXPECT_TRUE(host_ok("photoframe.local."));
    EXPECT_TRUE(host_ok("frame.lan"));
    EXPECT_TRUE(host_ok("frame.home"));
    EXPECT_TRUE(host_ok("frame.internal"));
    EXPECT_TRUE(host_ok("frame.home.arpa"));
    EXPECT_TRUE(host_ok("frame.localdomain:80"));
}

TEST(RequestGuardHost, PublicNamesAreRefused)
{
    EXPECT_FALSE(host_ok("evil.example"));
    EXPECT_FALSE(host_ok("photoframe.evil.example"));
    EXPECT_FALSE(host_ok("192.168.0.125.evil.example"));
    EXPECT_FALSE(host_ok("local.evil.example"));
    EXPECT_FALSE(host_ok("evil-local.com"));
}

TEST(RequestGuardHost, MalformedIsRefused)
{
    EXPECT_FALSE(host_ok(""));
    EXPECT_FALSE(host_ok(nullptr));
    EXPECT_FALSE(host_ok(":80"));
    EXPECT_FALSE(host_ok("[fe80::1"));
    EXPECT_FALSE(host_ok("1.2.3.4.5.example"));
}

TEST(RequestGuardHost, OwnNameUnderAnyDomain)
{
    EXPECT_TRUE(host_ok_named("LivingRoom.fritz.box"));
    EXPECT_TRUE(host_ok_named("living-room.attlocal.net:80"));
    EXPECT_FALSE(host_ok_named("photoframe.fritz.box"));
    EXPECT_FALSE(host_ok_named("living-room-x.evil.example"));
    // Without own names (default device name) the router domain is refused
    EXPECT_FALSE(host_ok("livingroom.fritz.box"));
}

TEST(RequestGuardOrigin, SameHostOnly)
{
    EXPECT_TRUE(request_guard_origin_allowed(nullptr, "photoframe.local"));
    EXPECT_TRUE(request_guard_origin_allowed("http://photoframe.local", "photoframe.local"));
    EXPECT_TRUE(request_guard_origin_allowed("http://192.168.0.125:8080", "192.168.0.125:8080"));
    EXPECT_TRUE(request_guard_origin_allowed("HTTP://PhotoFrame.local", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("http://evil.example", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("http://photoframe.local:8080", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("http://photoframe.localx", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("null", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("", "photoframe.local"));
    EXPECT_FALSE(request_guard_origin_allowed("http://photoframe.local", nullptr));
}

TEST(RequestGuardTest, TailnetNamesReachTheFrameButAreNotLocal)
{
    EXPECT_TRUE(request_guard_tailnet_host("Frame-1.tail12345.ts.net:80"));
    EXPECT_TRUE(request_guard_tailnet_host("frame-1.tail12345.ts.net."));
    for (auto host : {"ts.net", "evilts.net", "frame.ts.net.example.com", "frame.local", ""}) {
        EXPECT_FALSE(request_guard_tailnet_host(host)) << host;
    }
    EXPECT_FALSE(request_guard_tailnet_host(nullptr));
    // Funnel serves one to the internet: a Home Assistant there needs its
    // certificate checked
    EXPECT_FALSE(host_ok("ha.tail12345.ts.net"));
}
