// Host-test stub for freertos/semphr.h: single-threaded tests need no real
// locking, but a test can make creation or every take fail (fake_platform.c)
// to reach the firmware's out-of-memory and timeout paths.
#pragma once

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void *SemaphoreHandle_t;

extern int test_semaphore_create_fails;
extern int test_semaphore_take_fails;
// What another task does while a take waits
extern void (*test_semaphore_during_take)(void);

SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);
void vSemaphoreDelete(SemaphoreHandle_t sem);

#ifdef __cplusplus
}
#endif
