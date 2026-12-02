#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The update decisions of ota_manager.c, kept free of ESP-IDF so they are
// host-tested: which release asset to install, whether a check installs on
// its own, and what a boot does with firmware on trial.

// From GitHub's /releases/latest JSON: the release's tag into version and the
// https:// download address of this board's OTA binary
// (esp32-photoframe-<board_name>.bin) into url. False when either is
// missing, or the address isn't https:// or doesn't fit url.
bool ota_release_parse(const char *json, const char *board_name, char *version, size_t version_len,
                       char *url, size_t url_len);

// Whether a check that found `latest` (cmp: version_compare(current, latest))
// installs it without asking: only an automatic check, with automatic
// updates on, of a newer release this frame hasn't rolled back from, and
// never over a development build, which someone flashed on purpose
bool ota_should_auto_install(bool automatic_check, const char *current, int cmp,
                             bool auto_update_enabled, const char *latest,
                             const char *rolled_back_version);

// Whether an unattended install may run on a battery reading of `mv`
// (negative: unknown); below OTA_AUTO_MIN_BATTERY_MV it waits for the next
// daily check
bool ota_battery_voltage_allows_auto_update(int mv);

// Whether the remembered rolled-back version no longer matters: the frame
// now runs it or something newer (installed by hand, or a later release)
bool ota_rolled_back_is_stale(const char *current_version, const char *rolled_back_version);

typedef enum {
    // Back on the partition and version the update started from: the
    // bootloader rolled the trial firmware back. Remember it, end the trial.
    OTA_TRIAL_ROLLED_BACK,
    // Neither the firmware on trial nor rolled back from it: flashed by hand
    // since. End the trial.
    OTA_TRIAL_DROP,
    // Still on trial; store the crash count
    OTA_TRIAL_CONTINUE,
    // Crashed OTA_TRIAL_MAX_CRASHES times: go back to the partition it
    // updated from
    OTA_TRIAL_ROLL_BACK,
} ota_trial_action_t;

typedef enum {
    // A check ran to the end: its result is the answer
    OTA_CHECK_DONE,
    // A check was still running when the time ran out
    OTA_CHECK_TIMED_OUT,
    // A check couldn't be started (an install under way, or out of memory)
    OTA_CHECK_NOT_STARTED,
} ota_check_result_t;

// The frame's state as a requested check sees it, and the means to start one
// and to wait, so ota_check_and_wait runs on the host too
typedef struct {
    bool (*checking)(void *ctx);  // a check is running
    bool (*failed)(void *ctx);    // the last check ended in an error
    bool (*start)(void *ctx);     // start a check; false if refused
    void (*wait_1s)(void *ctx);
    void *ctx;
} ota_check_ops_t;

// A requested check (web UI, Home Assistant, an install asked for): a check
// already running (the boot, wake or daily one) answers instead, unless it
// failed, in which case another is started. timeout_s covers all the waiting.
ota_check_result_t ota_check_and_wait(const ota_check_ops_t *ops, int timeout_s);

// What a boot does with the trial recorded as from_label / from_version ->
// trial_version, running current_version from running_label.
// has_invalid_partition is asked only when the frame is back where the
// update started. *crashes holds the stored count and is advanced when this
// boot follows a crash.
ota_trial_action_t ota_trial_decide(const char *running_label, const char *current_version,
                                    const char *from_label, const char *from_version,
                                    const char *trial_version, bool (*has_invalid_partition)(void),
                                    bool reset_was_crash, uint8_t *crashes);
