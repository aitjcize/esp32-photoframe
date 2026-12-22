#ifndef OTA_MANAGER_H
#define OTA_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    OTA_STATE_IDLE,
    OTA_STATE_CHECKING,
    OTA_STATE_UPDATE_AVAILABLE,
    OTA_STATE_DOWNLOADING,
    OTA_STATE_INSTALLING,
    OTA_STATE_SUCCESS,
    OTA_STATE_ERROR
} ota_state_t;

typedef struct {
    ota_state_t state;
    bool dev_channel;
    char current_version[32];
    char latest_version[32];
    char error_message[128];
    int progress_percent;
    // A version this frame rolled back from; automatic updates skip it
    char rolled_back_version[32];
    char other_rolled_back_version[32];
} ota_status_t;

// Count a crash against firmware on trial after an update, and go back
// to the previous firmware after OTA_TRIAL_MAX_CRASHES
//
// Call right after nvs_flash_init(), before anything else that could crash;
// may restart. Runs before ota_manager_init().
void ota_trial_on_boot(void);

esp_err_t ota_manager_init(void);

// Save the channel and discard the previous offer. Refused during a check or install.
esp_err_t ota_set_channel(bool dev);

// Check the selected channel and wait for the answer
//
// A check already running (the boot, wake or daily one) answers instead,
// unless it fails. The timeout (seconds) covers the whole wait; running out
// gives ESP_ERR_TIMEOUT, and an install under way ESP_ERR_INVALID_STATE.
esp_err_t ota_check_for_update(bool *update_available, int timeout);

// Start the unattended check (at boot, or the daily one)
//
// Unlike a user's check, it installs what it finds when the auto_update
// setting is on: straight away on a frame that is awake, or when the scheduled
// wake calls ota_wake_start_pending_update().
esp_err_t ota_check_for_update_automatic(void);

// Mark this boot as a scheduled wake from deep sleep
//
// An automatic update then waits for ota_wake_start_pending_update(), and a
// finished install leaves the restart to ota_restart_if_installed().
void ota_defer_to_wake(void);

// Capture before notifying HA. A channel switch invalidates a delayed request.
uint32_t ota_channel_generation(void);

// Install the latest release, as someone asked for it
//
// Waits for a check already running, then checks itself, each up to
// OTA_REQUESTED_CHECK_WAIT_SEC, unless a check already found the release. Like
// ota_start_update(), it ignores auto_update.
//
// @return ESP_OK if the install started, ESP_ERR_NOT_FOUND if there is nothing
//         newer, another error if the check or install could not start
esp_err_t ota_install_latest(uint32_t generation);

// Have this wake install the latest release (Home Assistant queued it)
//
// The install starts in ota_wake_start_pending_update().
void ota_request_install(uint32_t generation);

// Install what this wake's automatic check found, if auto_update is on,
// or the latest release if ota_request_install() asked for it
//
// Waits up to OTA_WAKE_CHECK_WAIT_SEC for a check still running.
//
// @return true if an install started
bool ota_wake_start_pending_update(void);

// Wait for an install in progress to finish, up to max_sec
//
// For a scheduled wake about to sleep, so an install it started -- or one Home
// Assistant asked for during the wake (#170) -- isn't cut off. No install
// starts after it returns: the wake sleeps next.
void ota_wait_for_install(int max_sec);

// Restart into firmware this wake installed; returns if there is none
//
// The restarted boot finds ota_take_sleep_after_update() true and sleeps.
void ota_restart_if_installed(void);

// Whether this boot is the restart after a scheduled wake's install
//
// Clears the flag, so it is true for that one boot only, and only after the
// software restart: a power-on after power was lost in between stays up.
bool ota_take_sleep_after_update(void);

// Mark the firmware healthy: a scheduled wake showed a picture on it
//
// Ends the trial of a newly installed firmware (see OTA_TRIAL_MAX_CRASHES). A
// frame that stays up OTA_TRIAL_HEALTHY_SEC marks itself.
void ota_mark_healthy(void);

// Install the displayed channel and version, or pass NULL for both for a legacy request.
//
// @return ESP_ERR_NOT_FINISHED while this firmware is still on trial (an
//         install would overwrite the partition it goes back to),
//         ESP_ERR_INVALID_STATE with nothing to install or an update running
esp_err_t ota_start_update(const char *channel, const char *version);

// What a refused install says while the firmware is on trial
extern const char *const kOnTrialMessage;

// Install firmware uploaded from the web UI (#181), then restart
//
// Reads len bytes of an app image (esp32-photoframe-<board>.bin) through recv
// (an http_upload_recv_fn) straight into the next app partition. It goes on
// trial like a downloaded release. Refuses a merged image, another project's
// or another board's.
//
// @return ESP_OK once installed (the restart follows in 3 s); otherwise
//         *error says why, ESP_ERR_INVALID_STATE if a check or update is
//         running, ESP_ERR_NOT_FINISHED while on trial, ESP_ERR_INVALID_ARG
//         or ESP_ERR_INVALID_SIZE for a file that isn't this frame's firmware
esp_err_t ota_install_upload(int (*recv)(void *, char *, size_t), void *ctx, size_t len,
                             const char **error);
void ota_get_status(ota_status_t *status);
const char *ota_get_current_version(void);
bool ota_should_check_daily(void);
void ota_update_last_check_time(void);

#endif  // OTA_MANAGER_H
