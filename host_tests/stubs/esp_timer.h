// Host-test stub for esp_timer.h: time is a test-controlled counter, and
// timers are only recorded (fake_platform.c).
#pragma once

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_timer *esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void *arg);

typedef struct {
    esp_timer_cb_t callback;
    void *arg;
    const char *name;
} esp_timer_create_args_t;

extern int64_t test_esp_timer_now_us;
extern esp_err_t test_esp_timer_create_result;
extern esp_err_t test_esp_timer_start_result;
// Period of the last esp_timer_start_periodic, and the callback created
extern uint64_t test_esp_timer_last_period_us;
extern esp_timer_cb_t test_esp_timer_last_callback;

int64_t esp_timer_get_time(void);
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);

#ifdef __cplusplus
}
#endif
