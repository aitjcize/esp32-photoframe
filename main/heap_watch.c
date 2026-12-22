#include "heap_watch.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "heap";
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

// Internal DRAM survives a software panic reset. Reject incomplete writes.
static __NOINIT_ATTR volatile struct {
    heap_failure_t last;
    uint32_t check;
} saved;
static heap_failure_t previous;

static inline uint32_t IRAM_ATTR signature(void)
{
    return 0xf18763a9u ^ saved.last.failures ^ saved.last.bytes ^ saved.last.caps;
}

// Can run in an ISR or with cache disabled. No logs, heap calls or strings.
static void IRAM_ATTR failed(size_t bytes, uint32_t caps, const char *function)
{
    (void) function;
    portENTER_CRITICAL_SAFE(&lock);
    saved.check = 0;
    saved.last.failures++;
    saved.last.bytes = bytes;
    saved.last.caps = caps;
    saved.check = signature();
    portEXIT_CRITICAL_SAFE(&lock);
}

void heap_watch_start(bool after_panic)
{
    previous = (heap_failure_t){0};
    if (after_panic && saved.check && saved.check == signature()) {
        previous = saved.last;
    }
    saved.check = 0;
    saved.last = (heap_failure_t){0};
    if (heap_caps_register_failed_alloc_callback(failed) != ESP_OK) {
        ESP_LOGW(TAG, "Could not register allocation failure callback");
    }
}

heap_failure_t heap_watch_last(void)
{
    portENTER_CRITICAL_SAFE(&lock);
    heap_failure_t last = saved.last;
    portEXIT_CRITICAL_SAFE(&lock);
    return last;
}

void heap_watch_annotate(char *reason, size_t capacity)
{
    if (!previous.failures) {
        return;
    }
    char note[64];
    int n = snprintf(note, sizeof(note), " | last failed alloc %u B caps=0x%x",
                     (unsigned) previous.bytes, (unsigned) previous.caps);
    size_t len = strnlen(reason, capacity);
    if (n > 0 && (size_t) n < sizeof(note) && (size_t) n < capacity - len) {
        memcpy(reason + len, note, n + 1);
    }
}
