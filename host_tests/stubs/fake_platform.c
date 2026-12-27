// Host-test implementations of the small ESP-IDF platform pieces shared by
// most host builds: error names, mutexes and esp_timer.
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/semphr.h"

const char *esp_err_to_name(esp_err_t code)
{
    return code == ESP_OK ? "ESP_OK" : "ESP_ERR";
}

int test_semaphore_create_fails = 0;
int test_semaphore_take_fails = 0;
void (*test_semaphore_during_take)(void) = NULL;
static int s_mutex;

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return test_semaphore_create_fails ? NULL : &s_mutex;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
    (void) sem;
    (void) ticks;
    if (test_semaphore_during_take) {
        void (*other)(void) = test_semaphore_during_take;
        test_semaphore_during_take = NULL;
        other();
    }
    return test_semaphore_take_fails ? pdFALSE : pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{
    (void) sem;
    return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t sem)
{
    (void) sem;
}

int64_t test_esp_timer_now_us = 0;
esp_err_t test_esp_timer_create_result = ESP_OK;
esp_err_t test_esp_timer_start_result = ESP_OK;
uint64_t test_esp_timer_last_period_us = 0;
esp_timer_cb_t test_esp_timer_last_callback = NULL;
static int s_timer;

int64_t esp_timer_get_time(void)
{
    return test_esp_timer_now_us;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    if (test_esp_timer_create_result != ESP_OK) {
        return test_esp_timer_create_result;
    }
    test_esp_timer_last_callback = args->callback;
    *out = (esp_timer_handle_t) &s_timer;
    return ESP_OK;
}

esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us)
{
    (void) timer;
    if (test_esp_timer_start_result != ESP_OK) {
        return test_esp_timer_start_result;
    }
    test_esp_timer_last_period_us = period_us;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us)
{
    (void) timer;
    (void) timeout_us;
    return test_esp_timer_start_result;
}

esp_err_t esp_timer_stop(esp_timer_handle_t timer)
{
    (void) timer;
    return ESP_OK;
}

// A fixed sequence, so schedule ids are reproducible
uint32_t esp_random(void)
{
    static uint32_t state = 0x2545f491u;
    state = state * 1664525u + 1013904223u;
    return state;
}
