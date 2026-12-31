// Host-test stub for freertos/task.h
#pragma once

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef TEST_TASK_DELAY
void vTaskDelay(TickType_t ticks);
#else
static inline void vTaskDelay(TickType_t ticks)
{
    (void) ticks;
}
#endif

#ifdef __cplusplus
}
#endif
