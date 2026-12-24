#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Who wakes the frame for its next slot, and how it goes to sleep until then:
// the chip's own RTC (deep sleep), or a companion MCU that cuts the power.
// power_manager decides when; a scheduler only carries it out.

#ifdef __cplusplus
extern "C" {
#endif

// Kept across sleep
typedef struct {
    time_t target;               // the slot the last sleep aimed for, 0 if none
    time_t network_retry_after;  // network backoff (#121)
    uint32_t network_failures;
} wake_state_t;

typedef struct {
    bool timer;
    bool key;  // a wake key of its own: EXT0, or the companion's
    bool ext1;
    bool low_battery;
} wake_cause_t;

typedef struct {
    // Call once at boot, before anything else here
    //
    // @return the time, if the scheduler can estimate it, else 0
    time_t (*begin)(void);

    wake_state_t *(*state)(void);

    // What ended the last sleep; nothing set after any other reset
    wake_cause_t (*cause)(void);

    // Wake the frame this long after sleep() (at most once per sleep)
    void (*arm)(uint32_t seconds);

    // Does not return. Flush everything first.
    void (*sleep)(void);
} wake_scheduler_t;

extern const wake_scheduler_t wake_scheduler_rtc;
extern const wake_scheduler_t wake_scheduler_companion;

#ifdef __cplusplus
}
#endif
