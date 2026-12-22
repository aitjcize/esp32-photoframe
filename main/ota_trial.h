#pragma once

#include <stdbool.h>

#include "esp_err.h"

// The trial of newly installed firmware, kept in the "ota" NVS namespace: the
// partition and version an update started from, the version installed and its
// crashes so far, and failed Dev and release versions. Free of
// ESP-IDF partition calls (passed in) so it is host-tested; the write order is
// what specs/ota/OtaUpdate.tla checks against power loss.

// The running firmware, and the partition operations a boot may need
typedef struct {
    const char *running_label;
    const char *current_version;
    bool reset_was_crash;
    bool (*has_invalid_partition)(void);
    // Make the partition with this label boot next; false if it can't be booted
    bool (*set_boot)(const char *label);
    // Confirm the running image, so a rollback bootloader keeps it
    void (*confirm_running)(void);
    void (*restart)(void);
} ota_trial_boot_t;

// What a boot does with a trial (ota_trial_decide); may call restart. Also
// loads the rolled-back version.
void ota_trial_boot(const ota_trial_boot_t *boot);

// This boot runs firmware still on trial, not yet proven healthy
bool ota_trial_pending(void);

// Whether this boot has something to prove: a trial, or running a version it
// rolled back from (installed again by hand); ota_trial_mark_healthy ends it
bool ota_trial_awaits_health(const char *current_version);

// Last failed Dev hash or release tag, or "" if there is none.
const char *ota_trial_rolled_back(bool dev_build);

// Check the offered image against its own rollback record, even on tag deployments.
bool ota_trial_should_auto_install(bool automatic, const char *current, bool dev_channel,
                                   bool enabled, const char *latest);

// Put the version about to be installed on trial, before the boot partition
// switches to it; ends a trial of the running firmware
esp_err_t ota_trial_start(const char *from_label, const char *from_version, const char *version);

// Forget the trial ota_trial_start began: the install failed before the switch
void ota_trial_cancel(void);

// End the running firmware's trial, and forget a rolled-back version it is;
// false if it wasn't on trial
bool ota_trial_mark_healthy(const char *current_version);
