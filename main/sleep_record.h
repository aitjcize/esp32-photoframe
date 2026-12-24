#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "board_hal_companion.h"

// The wake state in NVS, for wake_scheduler_companion.c. The time the alarm was
// set for also stands in for a clock.

typedef struct {
    int64_t alarm_at;     // when the companion's alarm fires, 0 if not armed
    int64_t target;       // the slot it is for: alarm_at, or slightly earlier
    int64_t retry_after;  // network backoff (#121)
    uint32_t failures;
    uint32_t reserved;  // keeps the stored blob free of padding
} sleep_record_t;

void sleep_record_save(const sleep_record_t *record);

// @return false, with *record zeroed, if there is none
bool sleep_record_load(sleep_record_t *record);

// Seconds to arm the alarm for. An alarm that fires while the companion is
// still cutting the power is lost and the frame never wakes, so not too soon.
uint32_t sleep_record_alarm_delay(time_t target, time_t now);

// The time now, from the alarm: approximate, as the companion's oscillator is
//
// @param alarm_left Seconds left on the alarm at boot
// @param uptime Seconds since boot
// @return 0 if it can't be told
time_t sleep_record_clock(const sleep_record_t *record, board_hal_wake_t wake, uint32_t alarm_left,
                          uint32_t uptime);
