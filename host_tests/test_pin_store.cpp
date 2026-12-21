#include <gtest/gtest.h>

#include <string>
#include <vector>

extern "C" {
#include "esp_err.h"
#include "pin_store.h"
}

namespace
{

std::vector<uint8_t> Der(size_t len, uint8_t fill)
{
    return std::vector<uint8_t>(len, fill);
}

class PinStoreTest : public ::testing::Test
{
   protected:
    void TearDown() override
    {
        pin_store_clear(&s);
    }
    int Put(const char *url, const std::vector<uint8_t> &der)
    {
        return pin_store_put(&s, url, der.data(), der.size(), nullptr, 0);
    }
    pin_store_t s = {};
};

// Each server keeps its own pin; one on the same server replaces it
TEST_F(PinStoreTest, OnePinPerServer)
{
    ASSERT_EQ(Put("https://a.lan/image", Der(10, 1)), ESP_OK);
    ASSERT_EQ(Put("https://b.lan:8443/x", Der(20, 2)), ESP_OK);
    EXPECT_EQ(s.count, 2);
    EXPECT_EQ(pin_store_find(&s, "https://A.lan/other"), 0);
    EXPECT_EQ(pin_store_find(&s, "https://b.lan:8443/"), 1);
    EXPECT_EQ(pin_store_find(&s, "https://b.lan/"), -1);  // another port
    EXPECT_EQ(pin_store_find(&s, "http://a.lan/image"), -1);
    EXPECT_EQ(pin_store_find(&s, ""), -1);

    ASSERT_EQ(Put("https://a.lan/new", Der(30, 3)), ESP_OK);
    EXPECT_EQ(s.count, 2);
    EXPECT_EQ(s.pins[0].len, 30u);
    EXPECT_EQ(s.pins[0].der[0], 3);
    EXPECT_STREQ(s.pins[0].server, "https://a.lan/new");
}

TEST_F(PinStoreTest, RefusesWhatWontFit)
{
    for (int i = 0; i < PIN_STORE_MAX; i++) {
        ASSERT_EQ(Put(("https://h" + std::to_string(i) + "/").c_str(), Der(10, 1)), ESP_OK);
    }
    EXPECT_EQ(Put("https://one-more/", Der(10, 1)), ESP_ERR_INVALID_SIZE);
    // Replacing an existing server's pin still fits
    EXPECT_EQ(Put("https://h0/", Der(12, 1)), ESP_OK);
    pin_store_clear(&s);

    ASSERT_EQ(Put("https://a/", Der(PIN_STORE_MAX_BYTES - 100, 1)), ESP_OK);
    EXPECT_EQ(Put("https://b/", Der(101, 1)), ESP_ERR_INVALID_SIZE);
    EXPECT_EQ(s.count, 1);
    EXPECT_EQ(Put("https://b/", Der(100, 1)), ESP_OK);
    EXPECT_EQ(Put("https://a/", Der(0, 1)), ESP_ERR_INVALID_ARG);
}

// A save counts only the pins of the servers it keeps: a new server fits
// beside them while the others wait to be dropped
TEST_F(PinStoreTest, RoomBesideTheKeptServers)
{
    for (int i = 0; i < PIN_STORE_MAX; i++) {
        ASSERT_EQ(Put(("https://h" + std::to_string(i) + "/").c_str(), Der(10, 1)), ESP_OK);
    }
    std::vector<uint8_t> der = Der(10, 2);
    const char *keep[] = {"https://h0/", "https://new/"};
    EXPECT_EQ(pin_store_put(&s, "https://new/", der.data(), der.size(), keep, 2), ESP_OK);
    EXPECT_EQ(s.count, PIN_STORE_MAX + 1);  // the others stay until dropped
    const char *used[] = {"https://h0/x", "https://new/x"};
    EXPECT_EQ(pin_store_keep_used(&s, used, 2), PIN_STORE_MAX - 1);
    EXPECT_EQ(s.count, 2);
}

TEST_F(PinStoreTest, RemoveAndKeepUsed)
{
    Put("https://a/", Der(1, 1));
    Put("https://b/", Der(1, 2));
    Put("https://c/", Der(1, 3));
    EXPECT_TRUE(pin_store_remove(&s, "https://b/image"));
    EXPECT_FALSE(pin_store_remove(&s, "https://b/image"));
    ASSERT_EQ(s.count, 2);
    EXPECT_EQ(s.pins[1].der[0], 3);

    const char *urls[] = {"https://c/image", "", nullptr, "http://a/"};
    EXPECT_EQ(pin_store_keep_used(&s, urls, 4), 1);
    ASSERT_EQ(s.count, 1);
    EXPECT_STREQ(s.pins[0].server, "https://c/");
}

TEST_F(PinStoreTest, SerializesAndParsesBack)
{
    Put("https://a.lan/image", Der(300, 7));
    Put("https://b.lan:8443/", Der(5, 9));
    size_t len = 0;
    uint8_t *blob = pin_store_serialize(&s, &len);
    ASSERT_NE(blob, nullptr);

    pin_store_t back = {};
    ASSERT_TRUE(pin_store_parse(&back, blob, len));
    ASSERT_EQ(back.count, 2);
    EXPECT_STREQ(back.pins[0].server, "https://a.lan/image");
    EXPECT_EQ(back.pins[0].len, 300u);
    EXPECT_EQ(back.pins[1].der[4], 9);

    // Truncated or trailing bytes are refused, leaving nothing
    EXPECT_FALSE(pin_store_parse(&back, blob, len - 1));
    EXPECT_EQ(back.count, 0);
    std::vector<uint8_t> longer(blob, blob + len);
    longer.push_back(0);
    EXPECT_FALSE(pin_store_parse(&back, longer.data(), longer.size()));
    free(blob);

    pin_store_t empty = {};
    blob = pin_store_serialize(&empty, &len);
    EXPECT_EQ(len, 1u);
    EXPECT_TRUE(pin_store_parse(&back, blob, len));
    EXPECT_EQ(back.count, 0);
    free(blob);
}

TEST_F(PinStoreTest, CopyIsDeep)
{
    Put("https://a/", Der(4, 1));
    pin_store_t copy;
    ASSERT_TRUE(pin_store_copy(&copy, &s));
    pin_store_clear(&s);
    ASSERT_EQ(copy.count, 1);
    EXPECT_EQ(copy.pins[0].der[3], 1);
    pin_store_clear(&copy);
}

}  // namespace
