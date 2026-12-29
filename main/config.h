#ifndef CONFIG_H
#define CONFIG_H

#include <driver/gpio.h>

// Uncomment to debug deep sleep wake
// #define DEBUG_DEEP_SLEEP_WAKE

typedef enum {
    DISPLAY_ORIENTATION_LANDSCAPE = 0,
    DISPLAY_ORIENTATION_PORTRAIT = 1
} display_orientation_t;

// IP configuration mode (#43): DHCP (default) or a static address. The DNS
// override is independent — it applies in both modes (empty = automatic).
typedef enum { IP_MODE_DHCP = 0, IP_MODE_STATIC = 1 } ip_mode_t;

typedef enum { ROTATION_MODE_STORAGE = 0, ROTATION_MODE_URL = 1 } rotation_mode_t;

typedef enum { SD_ROTATION_RANDOM = 0, SD_ROTATION_SEQUENTIAL = 1 } sd_rotation_mode_t;

// Setting sizes and defaults, grouped as the settings are (see NVS below)
// General
#define DEVICE_NAME_MAX_LEN 64
#define TIMEZONE_MAX_LEN 64
#define DEFAULT_DEVICE_NAME "PhotoFrame"
#define DEFAULT_TIMEZONE "UTC0"

// Network
#define WIFI_SSID_MAX_LEN 33  // 32-byte SSID + NUL
#define WIFI_PASS_MAX_LEN 64
#define IP_ADDR_STR_MAX_LEN 16  // dotted IPv4 + NUL
#define NTP_SERVER_MAX_LEN 128
#define DEFAULT_NTP_SERVER "pool.ntp.org"

// Optional password guarding the device's own HTTP API (#130). Empty disables
// it, which is the default -- most frames live on a trusted home network.
#define HTTP_PASSWORD_MAX_LEN 64  // buffer size: at most 63 bytes of password

// Home Assistant
#define HA_URL_MAX_LEN 256
#define DEFAULT_HA_URL ""
#define STATUS_URL_MAX_LEN 256

// Auto Rotate
#define ROTATION_MODE_MAX_LEN 16

// Default rotation schedule for fresh / factory-reset devices: every 12 hours.
// Simplified 3-field cron: "minute hour day-of-week".
#define DEFAULT_ROTATE_CRON "0 */12 *"
#define MAX_CRON_RULES 7
#define CRON_RULE_MAX_LEN 64

// Auto Rotate - storage
#define DEFAULT_ALBUM_NAME "Default"

// Auto Rotate - URL
#define IMAGE_URL_MAX_LEN 256
#define CA_CERT_MAX_LEN 4096
#define ACCESS_TOKEN_MAX_LEN 512
#define HTTP_HEADER_KEY_MAX_LEN 64
#define HTTP_HEADER_VALUE_MAX_LEN 512
#define HTTP_ETAG_MAX_LEN 128
// X-Config-Payload, NUL included: seven schedules with their settings fit
#define REMOTE_CONFIG_MAX_LEN 8192

// Power: the low battery badge is drawn on the picture at or below this
// charge (percent)
#define LOW_BATTERY_THRESHOLD_DEFAULT 10
#define LOW_BATTERY_THRESHOLD_MIN 5
#define LOW_BATTERY_THRESHOLD_MAX 50

// AI API Keys
#define AI_API_KEY_MAX_LEN 256

#include "board_hal.h"

// Overridable so host tests can point the .current.* scheme at a local dir
#ifndef FS_MOUNT_POINT
#define FS_MOUNT_POINT "/storage"
#endif

#define IMAGE_DIRECTORY FS_MOUNT_POINT "/images"
#define DOWNLOAD_DIRECTORY IMAGE_DIRECTORY "/Downloads"

#define CURRENT_UPLOAD_PATH FS_MOUNT_POINT "/.current.tmp"
// A downloaded thumbnail waits here until its image is on the panel; the
// direct-display upload stages its thumbnail under the same name.
#define CURRENT_THUMB_UPLOAD_PATH FS_MOUNT_POINT "/.current_thumb.tmp"
// A multipart display upload, before it is displayed
#define CURRENT_MULTIPART_UPLOAD_NAME ".current_upload.tmp"
#define CURRENT_JPG_PATH FS_MOUNT_POINT "/.current.jpg"
// A pushed JPEG's original; .current.jpg holds only its thumbnail (SD only)
#define CURRENT_JPG_SRC_PATH FS_MOUNT_POINT "/.current.src.jpg"
#define CURRENT_BMP_PATH FS_MOUNT_POINT "/.current.bmp"
#define CURRENT_PNG_PATH FS_MOUNT_POINT "/.current.png"
#define CURRENT_EPD_PATH FS_MOUNT_POINT "/.current.epdgz"
#define CURRENT_IMAGE_LINK FS_MOUNT_POINT "/.current.lnk"
// What random rotation showed this cycle (shown_history.h)
#define SHOWN_HISTORY_PATH FS_MOUNT_POINT "/.shown"
#define CURRENT_CALIBRATION_PATH FS_MOUNT_POINT "/.calibration.png"

#ifdef DEBUG_DEEP_SLEEP_WAKE
#define AUTO_SLEEP_TIMEOUT_SEC 60
#else
#define AUTO_SLEEP_TIMEOUT_SEC 120
#endif

// Longer auto-sleep window during out-of-box setup (captive-portal
// provisioning), so the user has time to scan the QR code and configure WiFi
// via the app before the device sleeps.
#define OOBE_AUTO_SLEEP_TIMEOUT_SEC 600

// If a timer wake turns out to be early (RTC drift revealed by external RTC
// restore or NTP sync), rotate anyway when the scheduled time is at most this
// close; otherwise go back to sleep until the scheduled time. Must stay
// shorter than the time a rotation takes end-to-end: a rotation that starts
// within tolerance then finishes past its scheduled minute, so the next
// wake-up computation lands on the following scheduled time instead of
// re-firing the one that was just serviced.
#define EARLY_WAKE_TOLERANCE_SEC 5

// Upper bound on how long a server may ask us to stay awake after rotating (via
// the X-Post-Rotate-Wait-Sec image-response header) so it can pull our config.
// Caps a misbehaving/hostile server from keeping the frame awake and draining
// the battery.
#define POST_ROTATE_WAIT_MAX_SEC 30

// How long HA-configured frames keep the HTTP server up after rotating so a
// late config push can land. A server-requested post-rotate wait can extend it.
#define HA_CONFIG_WINDOW_SEC 10

// Image fetch timing (#121). FETCH_IO_TIMEOUT_MS bounds each socket operation
// (connect, time to first byte, and every wait for more data), so a dead link
// fails fast while a slow one still finishes. Retries only start while the
// fetch has used less than FETCH_RETRY_BUDGET_MS in total: quick failures
// (refused, DNS, HTTP error) get retried, but an attempt that already ran into
// the I/O timeout is not repeated. A frame on weak WiFi can legitimately need
// 30-80 s for one image, so this is not a cap on a single transfer; the
// auto-sleep timer remains the backstop for that.
#define FETCH_IO_TIMEOUT_MS 30000
#define FETCH_RETRY_BUDGET_MS 20000
// Pause between fetch attempts; counted against FETCH_RETRY_BUDGET_MS.
#define FETCH_RETRY_DELAY_MS 3000

// NVS: the settings namespace, then each group's keys in the order the
// settings are kept in config_manager
#define NVS_NAMESPACE "photoframe"
// The panel the board drives: kept in its own namespace, which a factory reset
// writes back after erasing the rest (the panel is hardware, not a setting)
#define NVS_PANEL_NAMESPACE "panel"
#define NVS_PANEL_ID_KEY "id"
#define NVS_SETUP_COMPLETE_KEY "setup_complete"
// Set once the "Wi-Fi password rejected" screen is on the panel, so scheduled
// wakes don't redraw it; cleared when WiFi connects again
#define NVS_WIFI_REJECTED_SHOWN_KEY "wifi_rej_shown"

// General
#define NVS_DEVICE_NAME_KEY "device_name"
#define NVS_DISPLAY_ORIENTATION_KEY "disp_orient"
#define NVS_DISPLAY_ROTATION_DEG_KEY "disp_rot_deg"
#define NVS_TIMEZONE_KEY "timezone"

// Network: the WiFi network, static IP instead of DHCP, DNS override and custom
// NTP server (#43)
#define NVS_WIFI_SSID_KEY "wifi_ssid"
#define NVS_WIFI_PASS_KEY "wifi_pass"
// WiFi operating mode (wifi_op_mode_t, #90), STA when unset
#define NVS_WIFI_OP_MODE_KEY "wifi_op_mode"
// The standalone hotspot's WPA2 password: drawn once, kept so phones rejoin
#define NVS_HOTSPOT_PASS_KEY "hotspot_pass"
// The setup hotspot's password, kept until setup finishes so the QR left on
// the panel of a frame that fell asleep mid-setup still works
#define NVS_SETUP_PASS_KEY "setup_pass"
// Set while the standalone hotspot's password still has to be shown on the panel
#define NVS_HOTSPOT_QR_KEY "hotspot_qr"
// Set by the wake-key hold until setup completes: the owner asked for setup,
// so wifi.txt on the card is not imported meanwhile
#define NVS_WIFI_SKIP_SD_KEY "wifi_skip_sd"
#define NVS_IP_MODE_KEY "ip_mode"
#define NVS_STATIC_IP_KEY "static_ip"
#define NVS_STATIC_NETMASK_KEY "static_mask"
#define NVS_STATIC_GATEWAY_KEY "static_gw"
#define NVS_DNS_SERVER_KEY "dns_server"
#define NVS_NTP_SERVER_KEY "ntp_server"

// Device API password (#130)
#define NVS_HTTP_PASSWORD_KEY "http_password"

// Tailscale
#define NVS_TAILSCALE_KEY "tailscale"

// Home Assistant
#define NVS_HA_URL_KEY "ha_url"
#define NVS_STATUS_URL_KEY "status_url"

// Auto Rotate
#define NVS_AUTO_ROTATE_KEY "auto_rotate"
#define NVS_ROTATE_CRON_KEY "rotate_cron"
#define NVS_ROTATE_SCHEDULES_KEY "rot_scheds"  // rotate_schedules JSON, defaults left out
// The checksum of the rot_scheds a save is writing, set until the older keys
// are written too: with it stored, they lag it and aren't an older
// firmware's edits. Without it stored yet, they are still the last save's.
#define NVS_ROTATE_MIRROR_PENDING_KEY "rot_mirsum"
#define NVS_ROTATE_MIRROR_OLD_KEY "rot_mirror"  // a development build's flag, erased
#define NVS_ROTATE_INTERVAL_KEY "rotate_int"    // legacy: read once to migrate to cron
#define NVS_ROTATION_MODE_KEY "rotation_mode"
#define NVS_SLEEP_SCHEDULE_ENABLED_KEY "sleep_sched_en"
#define NVS_SLEEP_SCHEDULE_START_KEY "sleep_start"
#define NVS_SLEEP_SCHEDULE_END_KEY "sleep_end"

// Auto Rotate - storage
#define NVS_SD_ROTATION_MODE_KEY "sd_rot_mode"
#define NVS_LAST_INDEX_KEY "last_idx"
#define NVS_ENABLED_ALBUMS_KEY "enabled_albums"

// Auto Rotate - URL
#define NVS_IMAGE_URL_KEY "image_url"
#define NVS_CA_CERT_KEY "ca_cert"
#define NVS_CA_CERT_SUM_KEY "ca_cert_sum"  // ca_cert's checksum, to spot one older firmware wrote
#define NVS_CA_CERT_SERVER_KEY "ca_cert_srv"  // the server ca_cert is pinned for
#define NVS_CA_PINS_KEY "ca_pins"             // every server's pin, see pin_store.h
#define NVS_ACCESS_TOKEN_KEY "access_token"
#define NVS_HTTP_HEADER_KEY_KEY "http_hdr_key"
#define NVS_HTTP_HEADER_VALUE_KEY "http_hdr_val"
#define NVS_SAVE_DOWNLOADED_KEY "save_dl"
#define NVS_IMAGE_ETAG_KEY "image_etag"
#define NVS_ETAG_URL_KEY "etag_url"          // "<url>\n<etag>": the URL image_etag came from
#define NVS_DOWNLOAD_SCOPE0_KEY "dl_scope0"  // the server Downloads copies before scopes came from
#define NVS_LAST_FETCH_ERROR_KEY "last_fetch_err"

// Power
#define NVS_DEEP_SLEEP_KEY "deep_sleep"
#define NVS_BT_WAKE_KEY "bt_wake"
#define NVS_LOW_BATT_IND_KEY "low_batt_ind"
#define NVS_LOW_BATT_THR_KEY "low_batt_thr"

// AI API Keys (for webapp client use)
#define NVS_OPENAI_API_KEY_KEY "openai_key"
#define NVS_GOOGLE_API_KEY_KEY "google_key"

// Firmware updates. The channel shares the OTA namespace with its cached offer.
#define NVS_OTA_NAMESPACE "ota"
#define NVS_OTA_DEV_CHANNEL_KEY "dev_channel"
#define NVS_AUTO_UPDATE_KEY "auto_update"  // NVS_NAMESPACE

// Debugging
#define NVS_DEBUG_LOG_KEY "debug_log"
#define NVS_LAST_CRASH_KEY "last_crash"

// Config sync
#define NVS_CONFIG_LAST_UPDATED_KEY "cfg_updated"

// OTA Configuration
#define GITHUB_API_URL "https://api.github.com/repos/aitjcize/esp32-photoframe/releases/latest"
// Automatic updates (auto_update setting) skip a frame on battery below this
// voltage and retry at the next daily check. Voltage, not percentage: the
// percentage some boards report is unreliable. For a LiPo cell; a board with
// other batteries defines BOARD_HAL_OTA_MIN_BATTERY_MV.
#define OTA_AUTO_MIN_BATTERY_MV 3600
// How long a scheduled wake waits for its daily check to finish before deciding
// whether to update, and for an install in progress before going back to sleep
// (#170). A wake that runs out sleeps on the current firmware.
#define OTA_WAKE_CHECK_WAIT_SEC 20
#define OTA_WAKE_INSTALL_MAX_SEC 300
// How long an install someone asked for (Home Assistant's queued install) waits
// for the check that finds the release, as the web UI's Check does
#define OTA_REQUESTED_CHECK_WAIT_SEC 30
#define OTA_CHECK_INTERVAL_MS (24 * 60 * 60 * 1000)  // 24 hours
// Firmware this frame installed is on trial until it stays up this long, or a
// scheduled wake shows a picture on it. If it crashes (panic or watchdog reset)
// this many times first, the frame goes back to the firmware it updated from
// and stops installing that version on its own (a user can still install it).
#define OTA_TRIAL_HEALTHY_SEC 300
#define OTA_TRIAL_MAX_CRASHES 3

#endif
