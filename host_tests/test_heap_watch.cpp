#include <gtest/gtest.h>

extern "C" {
#include "esp_heap_caps.h"
#include "heap_watch.h"
}

static esp_alloc_failed_hook_t fail;

extern "C" esp_err_t heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t hook)
{
    fail = hook;
    return ESP_OK;
}

TEST(HeapWatch, CountsFailuresAndKeepsLatestRequest)
{
    heap_watch_start(false);
    ASSERT_NE(fail, nullptr);
    EXPECT_EQ(heap_watch_last().failures, 0u);
    fail(8192, MALLOC_CAP_SPIRAM, "calloc");
    fail(32, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, nullptr);
    auto s = heap_watch_last();
    EXPECT_EQ(s.failures, 2u);
    EXPECT_EQ(s.bytes, 32u);
    EXPECT_EQ(s.caps, 0x804u);
}

TEST(HeapWatch, PanicPreservesEvidenceOnceWithoutMixingBoots)
{
    heap_watch_start(false);
    fail(32, 0x804, "malloc");
    heap_watch_start(true);
    EXPECT_EQ(heap_watch_last().failures, 0u);
    fail(128, MALLOC_CAP_DEFAULT, nullptr);
    char reason[128] = "abort()";
    heap_watch_annotate(reason, sizeof(reason));
    EXPECT_STREQ(reason, "abort() | last failed alloc 32 B caps=0x804");
    char full[10] = "watchdog";
    heap_watch_annotate(full, sizeof(full));
    EXPECT_STREQ(full, "watchdog");
    heap_watch_start(false);
    heap_watch_annotate(full, sizeof(full));
    heap_watch_start(true);
    char clean[128] = "panic";
    heap_watch_annotate(clean, sizeof(clean));
    EXPECT_STREQ(clean, "panic");
}

TEST(HeapWatch, NormalResetDiscardsEarlierFailures)
{
    heap_watch_start(false);
    fail(32, 0x804, nullptr);
    heap_watch_start(false);
    char reason[128] = "unrelated";
    heap_watch_annotate(reason, sizeof(reason));
    EXPECT_STREQ(reason, "unrelated");
    EXPECT_EQ(heap_watch_last().failures, 0u);
}
