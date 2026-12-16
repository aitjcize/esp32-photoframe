#pragma once

#include <stdbool.h>

// A scheduled wake's handshake with installs (ota_wait_for_install): what
// specs/ota/OtaWake.tla checks, free of ESP-IDF so it is host-tested. The
// caller holds ota_status_mutex around each call with what it reads.

typedef enum {
    OTA_WAKE_WAIT,         // an install runs and there is time left
    OTA_WAKE_DONE,         // nothing runs: sleep
    OTA_WAKE_CANCEL,       // out of time: cancel the install, then sleep
    OTA_WAKE_WAIT_FINISH,  // out of time, but it is switching the boot partition
} ota_wake_step_t;

// One look at the install by a wake waiting to sleep. Any answer but
// OTA_WAKE_WAIT closes installs (ota_wake_admits) in the same locked region,
// so none can start, and finish, behind the sleep.
ota_wake_step_t ota_wake_wait_step(bool install_running, bool finishing, bool out_of_time);

// Whether reserve() may start a check (always) or an install (not once closed)
bool ota_wake_admits(bool is_check, bool installs_closed);

// Whether a boot that finds the sleep_after flag sleeps at once: only the
// restart the wake made into its install, not a power-on after a power loss
// in between (the owner may be holding the frame).
bool ota_wake_sleeps_after(bool flag, bool software_restart);
