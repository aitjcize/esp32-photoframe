// What a press of the KEY button means, awake and when it woke the frame.

#include <gtest/gtest.h>

extern "C" {
#include "key_policy.h"
}

TEST(KeyPressKind, ByHoldTime)
{
    EXPECT_EQ(key_press_kind(0), KEY_PRESS_NOISE);
    EXPECT_EQ(key_press_kind(49), KEY_PRESS_NOISE);
    EXPECT_EQ(key_press_kind(50), KEY_PRESS_SHORT);
    EXPECT_EQ(key_press_kind(1499), KEY_PRESS_SHORT);
    EXPECT_EQ(key_press_kind(1500), KEY_PRESS_LONG);
    EXPECT_EQ(key_press_kind(5000), KEY_PRESS_LONG);
    EXPECT_EQ(key_press_kind(5001), KEY_PRESS_IGNORED);
    EXPECT_EQ(key_press_kind(UINT32_MAX), KEY_PRESS_IGNORED);
}

TEST(KeyWakeKind, DecidesWithoutWaitingForTheRelease)
{
    EXPECT_EQ(key_wake_kind(true, 300), KEY_WAKE_PENDING);
    EXPECT_EQ(key_wake_kind(true, 1499), KEY_WAKE_PENDING);
    EXPECT_EQ(key_wake_kind(true, 1500), KEY_WAKE_LONG);
    EXPECT_EQ(key_wake_kind(false, 300), KEY_WAKE_SHORT);
    EXPECT_EQ(key_wake_kind(false, 2000), KEY_WAKE_SHORT);  // released: decided already
}
