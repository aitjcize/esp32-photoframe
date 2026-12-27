#include "clock_sync.h"

#include <time.h>

#include "periodic_tasks.h"
#include "wake_policy.h"

// Stored like a periodic task's last run. The sync's own won't do: without an
// external RTC every boot clears it.
#define CLOCK_TRY_NAME "clock_try"

bool clock_sync_due(void)
{
    int64_t last = 0;
    if (periodic_tasks_get_last_run(CLOCK_TRY_NAME, &last) != ESP_OK) {
        return true;
    }
    return wake_policy_clock_sync_due(last, time(NULL));
}

void clock_sync_begin(void)
{
    periodic_tasks_update_last_run(CLOCK_TRY_NAME);
    // Due here a few hours before the task itself would be
    periodic_tasks_force_run(SNTP_TASK_NAME);
}

void clock_sync_done(void)
{
    // Again: begin() had the time from before the correction
    periodic_tasks_update_last_run(CLOCK_TRY_NAME);
}

void clock_sync_forget_try(void)
{
    periodic_tasks_force_run(CLOCK_TRY_NAME);
}
