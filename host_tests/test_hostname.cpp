// Host names derived from the device name (hostname.c): the mDNS name
// (<name>.local) and the DHCP name routers list. The request guard also
// derives the frame's own names from these.

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

extern "C" {
#include "hostname.h"
}

namespace
{

std::string Mdns(const char *name, size_t len = 64)
{
    char out[64];
    sanitize_hostname(name, out, len);
    return out;
}

std::string Dhcp(const char *name, size_t len = 64)
{
    char out[64];
    sanitize_dhcp_hostname(name, out, len);
    return out;
}

TEST(Hostname, MdnsNameIsLowercaseWithSingleHyphens)
{
    struct Case {
        const char *name;
        const char *host;
    } cases[] = {
        {"Living Room PhotoFrame", "living-room-photoframe"},
        {"PhotoFrame", "photoframe"},
        {"frame-2", "frame-2"},
        {"A  &  B", "a-b"},
        {"  Leading", "leading"},
        {"Trailing!!", "trailing"},
        {"Caf\xC3\xA9 Frame", "caf-frame"},
        {"x_y.z", "x-y-z"},
        {"123", "123"},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(Mdns(c.name), c.host) << c.name;
    }
}

TEST(Hostname, MdnsNameFallsBackWhenNothingIsLeft)
{
    EXPECT_EQ(Mdns(""), "photoframe");
    EXPECT_EQ(Mdns("!!!"), "photoframe");
    EXPECT_EQ(Mdns("\xE5\xAE\xB6"), "photoframe");
    EXPECT_EQ(Mdns("", 5), "phot");
}

TEST(Hostname, MdnsNameStopsAtTheBufferSize)
{
    EXPECT_EQ(Mdns("abcdefgh", 5), "abcd");
    // A cut right after a separator doesn't leave a trailing hyphen
    EXPECT_EQ(Mdns("abc def", 5), "abc");
}

TEST(Hostname, DhcpNameKeepsCaseAndDropsEverythingElse)
{
    struct Case {
        const char *name;
        const char *host;
    } cases[] = {
        {"Living Room PhotoFrame", "LivingRoomPhotoFrame"},
        {"frame-2", "frame2"},
        {"A & B", "AB"},
        {"Caf\xC3\xA9", "Caf"},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(Dhcp(c.name), c.host) << c.name;
    }
}

TEST(Hostname, DhcpNameFallsBackAndTruncates)
{
    EXPECT_EQ(Dhcp(""), "PhotoFrame");
    EXPECT_EQ(Dhcp("- -"), "PhotoFrame");
    EXPECT_EQ(Dhcp("", 6), "Photo");
    EXPECT_EQ(Dhcp("abcdefgh", 4), "abc");
}

// The names a request may be addressed to besides the IP and <name>.local
TEST(Hostname, OwnNamesOnlyOnceRenamed)
{
    char mdns[64], dhcp[64];
    EXPECT_EQ(hostname_own_names("Kitchen Frame", "PhotoFrame", mdns, dhcp, sizeof(mdns)), 2u);
    EXPECT_STREQ(mdns, "kitchen-frame");
    EXPECT_STREQ(dhcp, "KitchenFrame");
    // The default name, in any spelling that gives the same mDNS name, is
    // shared by every frame
    EXPECT_EQ(hostname_own_names("PhotoFrame", "PhotoFrame", mdns, dhcp, sizeof(mdns)), 0u);
    EXPECT_EQ(hostname_own_names("photo frame", "PhotoFrame", mdns, dhcp, sizeof(mdns)), 2u);
    EXPECT_EQ(hostname_own_names("PHOTOFRAME!", "PhotoFrame", mdns, dhcp, sizeof(mdns)), 0u);
    // A name with nothing usable falls back to the default
    EXPECT_EQ(hostname_own_names("", "PhotoFrame", mdns, dhcp, sizeof(mdns)), 0u);
}

}  // namespace
