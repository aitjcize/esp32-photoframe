#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The update decisions of ota_manager.c, kept free of ESP-IDF so they are
// host-tested: which release asset to install, whether a check installs on
// its own, and what a boot does with firmware on trial.

// Accept a single channel field. cJSON otherwise truncates escaped NULs.
bool ota_parse_channel(const char *body, size_t length, bool *dev);

// Capture the selected channel and its generation together before notifying HA.
typedef struct {
    const char *name;  // static "stable" or "dev", NULL if unavailable
    uint32_t generation;
} ota_channel_t;

typedef struct {
    ota_channel_t channel;  // generation zero means no install request
    char version[32];       // empty for an older HA's request to install the latest
} ota_request_t;

typedef struct {
    const char *channel;
    const char *version;
    uint32_t generation;
} ota_target_t;

// The target borrows the version in the request until reserve() checks it.
ota_target_t ota_request_target(const ota_request_t *request);

// The UI supplies both fields, legacy callers neither. HA captures a generation
// before asking for an install so even switching away and back cancels it.
bool ota_target_matches(const ota_target_t *target, bool dev, const char *latest,
                        uint32_t generation);

// The ESP app descriptor stores each string in a fixed 32-byte field.
bool ota_image_matches(const char *project, const char *version, const char *expected_project,
                       const char *expected_version);

// From GitHub's /releases/latest JSON: the release's tag into version and the
// https:// download address of this board's OTA binary
// (esp32-photoframe-<board_name>.bin) into url. False when either is
// missing, or the address isn't https:// or doesn't fit url.
bool ota_release_parse(const char *json, const char *board_name, char *version, size_t version_len,
                       char *url, size_t url_len);

// The web flasher's Dev manifest contains several flash parts. OTA can
// install only this board's application at the project's fixed app offset.
#define OTA_PAGES_URL "https://aitjcize.github.io/esp32-photoframe/"
bool ota_dev_parse(const char *json, const char *board, char *version, size_t version_len,
                   char *url, size_t url_len);

// A Dev hash identifies an image but doesn't order it. A tag deployment
// may publish the same release binary to both channels.
bool ota_update_available(bool dev_channel, const char *current, const char *latest);

// Only an automatic check with auto-update enabled may install. Stable
// never automatically replaces a test build flashed by hand.
bool ota_should_auto_install(bool automatic_check, const char *current, bool dev_channel,
                             bool auto_update_enabled, const char *latest,
                             const char *rolled_back_version);

// How long after an unattended update's `tries`-th try in a row that didn't
// conclude the next may start: soon at first, then once a day, so an update that
// can't succeed doesn't drain the battery
uint32_t ota_retry_delay_sec(int tries);

// How many seconds to wait before asking for the release again, after the
// `tries`-th try of one check got no whole answer `elapsed_s` seconds into it;
// 0 to give up. Even a last try that times out (10 s) ends within the 20 seconds
// a scheduled wake waits (OTA_WAKE_CHECK_WAIT_SEC).
int ota_check_retry_sec(int tries, int elapsed_s);

// Whether an unattended install may run on a battery reading of `mv`
// (negative: unknown); below min_mv it waits a day
bool ota_battery_voltage_allows_auto_update(int mv, int min_mv);

// Whether the remembered rolled-back version no longer matters at boot: the
// frame runs something newer. Running that version again (installed by hand)
// forgets it only once it proves healthy (ota_trial_mark_healthy).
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
    // the running check may also install; false if none runs any more. Only
    // ota_check_automatic uses it.
    bool (*join)(void *ctx);
    void *ctx;
} ota_check_ops_t;

// A requested check (web UI, Home Assistant, an install asked for): a check
// already running (the boot, wake or daily one) answers instead, unless it
// failed, in which case another is started. timeout_s covers all the waiting.
ota_check_result_t ota_check_and_wait(const ota_check_ops_t *ops, int timeout_s);

// The boot's own check, the one that may install. One the owner started, whose
// answer would only show, takes that over instead of a second request. False
// with an install under way, or out of memory.
bool ota_check_automatic(const ota_check_ops_t *ops);

// What a boot does with the trial recorded as from_label / from_version ->
// trial_version, running current_version from running_label. Back where the
// update started, the trial firmware having run (ran) or a partition the
// bootloader marked invalid means it was rolled back; has_invalid_partition is
// asked only then, and only if it didn't run. *crashes holds the stored count and is advanced when
// this boot follows a crash.
ota_trial_action_t ota_trial_decide(const char *running_label, const char *current_version,
                                    const char *from_label, const char *from_version,
                                    const char *trial_version, bool (*has_invalid_partition)(void),
                                    bool ran, bool reset_was_crash, uint8_t *crashes);

// --- Firmware uploaded from the web UI (#181) ---

// How many of an uploaded file's first bytes ota_upload_check_header reads:
// the image header, the first segment's header and the app description up to
// the end of its project name
#define OTA_UPLOAD_HEADER_LEN 112

typedef enum {
    OTA_UPLOAD_IMAGE_OK,
    // Not an app image: the merged file (bootloader first) or something else
    OTA_UPLOAD_IMAGE_NOT_APP,
    // An app image of another project
    OTA_UPLOAD_IMAGE_OTHER_PROJECT,
} ota_upload_image_t;

// Whether the first len bytes of an upload are an app image of `project`; its
// version goes into version. Fewer than OTA_UPLOAD_HEADER_LEN bytes is not one.
ota_upload_image_t ota_upload_check_header(const uint8_t *buf, size_t len, const char *project,
                                           char *version, size_t version_len);

// Each firmware carries OTA_BOARD_MARKER followed by its board's name, so an
// upload built for another board is caught before it is booted
#define OTA_BOARD_MARKER "PHOTOFRAME_BOARD:"
#define OTA_BOARD_NAME_MAX 48

typedef struct {
    size_t matched;  // bytes of OTA_BOARD_MARKER matched so far
    bool in_name;    // reading the name after the marker
    size_t name_len;
    char name[OTA_BOARD_NAME_MAX];
    char board[OTA_BOARD_NAME_MAX];  // the first name found, or empty
} ota_board_scan_t;

void ota_board_scan_init(ota_board_scan_t *scan);
// Feed the image as it streams in, in pieces of any size
void ota_board_scan_feed(ota_board_scan_t *scan, const uint8_t *data, size_t len);

// Whether an upload whose board marker names image_board may replace this
// board's firmware; empty means it was built before the marker existed
bool ota_upload_board_ok(const char *image_board, const char *board);
