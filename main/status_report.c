#include "status_report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "config_manager.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "notify_post.h"
#include "psram.h"
#include "tailscale.h"
#include "url_util.h"
#include "wifi_manager.h"

static const char *TAG = "status_report";

// A server may take a frame as gone after two missed reports
#define ONLINE_INTERVAL_US (5 * 60 * 1000000LL)
#define ONLINE_RETRY_US (60 * 1000000LL)

// A report under way may still wait for a slow server
#define SEND_LOCK_MS 10000

// Of the tick's task alone: when to report next, and to which URL
static int64_t next_online_us;
static char online_url[STATUS_URL_MAX_LEN];
static volatile bool unreachable;  // at the last request
static volatile bool awake;
static volatile bool sleeping;
// A report still under way when the frame sleeps must not arrive after the
// offline one
static SemaphoreHandle_t send_lock;

esp_err_t status_report_init(void)
{
    send_lock = xSemaphoreCreateMutex();
    return send_lock ? ESP_OK : ESP_ERR_NO_MEM;
}

// The first schedule fetching from url's server. The caller frees it; NULL
// when there is none.
static schedule_t *schedule_of(const char *url)
{
    schedule_t *sched = psram_calloc(1, sizeof(*sched));
    for (int i = 0; sched && config_manager_copy_schedule(i, sched); i++) {
        if (sched->source == RULE_SOURCE_URL && url_same_server(sched->url, url)) {
            return sched;
        }
    }
    free(sched);
    return NULL;
}

void status_report_fetched(const char *url, bool answered)
{
    char status_url[STATUS_URL_MAX_LEN];
    if (config_manager_copy_status_url(status_url) && url_same_server(url, status_url)) {
        unreachable = !answered;
    }
}

bool status_report_wanted(void)
{
    char url[STATUS_URL_MAX_LEN];
    return config_manager_copy_status_url(url);
}

// The caller holds send_lock
static esp_err_t send_state(const char *url, const char *state, int timeout_ms)
{
    schedule_t *sched = schedule_of(url);
    notify_target_t to = {
        .url = url,
        .route = tailscale_notify_route(url, state),
        .timeout_ms = timeout_ms,
        .login = sched,
    };
    notify_result_t result;
    esp_err_t err = notify_post(&to, state, &result);
    free(sched);
    unreachable = result.status == 0;
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Reported the frame %s", state);
    }
    return err;
}

void status_report_awake(void)
{
    awake = true;
}

void status_report_tick(void)
{
    char url[STATUS_URL_MAX_LEN];
    if (!awake || sleeping || !config_manager_copy_status_url(url) ||
        !wifi_manager_is_connected()) {
        return;
    }
    // A new URL is told at once
    if (strcmp(url, online_url) == 0 && esp_timer_get_time() < next_online_us) {
        return;
    }
    if (xSemaphoreTake(send_lock, pdMS_TO_TICKS(SEND_LOCK_MS)) != pdTRUE) {
        return;
    }
    if (!sleeping) {
        esp_err_t err = send_state(url, "online", 5000);
        snprintf(online_url, sizeof(online_url), "%s", url);
        next_online_us =
            esp_timer_get_time() + (err == ESP_OK ? ONLINE_INTERVAL_US : ONLINE_RETRY_US);
    }
    xSemaphoreGive(send_lock);
}

void status_report_offline(void)
{
    sleeping = true;
    char url[STATUS_URL_MAX_LEN];
    if (!config_manager_copy_status_url(url) || unreachable ||
        xSemaphoreTake(send_lock, pdMS_TO_TICKS(SEND_LOCK_MS)) != pdTRUE) {
        return;
    }
    // No use waiting for a server that didn't answer just now, also to the
    // report this one waited for
    if (!unreachable) {
        send_state(url, "offline", 3000);
    }
    xSemaphoreGive(send_lock);
}

bool status_report_needs_tailscale(void)
{
    char url[STATUS_URL_MAX_LEN];
    return config_manager_copy_status_url(url) && tailscale_needed(url);
}

void status_report_wait_tailscale(void)
{
    char url[STATUS_URL_MAX_LEN];
    if (config_manager_copy_status_url(url)) {
        tailscale_route(url);
    }
}
