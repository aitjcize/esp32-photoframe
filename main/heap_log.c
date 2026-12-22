#include "heap_log.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "heap_report.h"

static heap_region_t region(uint32_t caps)
{
    return (heap_region_t){
        .free = heap_caps_get_free_size(caps),
        .largest = heap_caps_get_largest_free_block(caps),
        .min_free = heap_caps_get_minimum_free_size(caps),
    };
}

void heap_log(const char *tag, const char *what)
{
    heap_region_t internal = region(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    heap_region_t psram = region(MALLOC_CAP_SPIRAM);
    char line[HEAP_REPORT_LINE_MAX];
    heap_report_format(&internal, &psram, line, sizeof(line));
    ESP_LOGI(tag, "Heap %s: %s", what, line);
}
