#include "ota_policy.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "esp_log.h"
#include "version.h"

static const char *TAG = "ota_manager";

bool ota_parse_channel(const char *body, size_t length, bool *dev)
{
    if (strlen(body) != length || strstr(body, "\\u0000")) {
        return false;
    }
    cJSON *json = cJSON_ParseWithOpts(body, NULL, true);
    const char *channel = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "channel"));
    bool valid = cJSON_IsObject(json) && cJSON_GetArraySize(json) == 1 && channel &&
                 (!strcmp(channel, "stable") || !strcmp(channel, "dev"));
    if (valid) {
        *dev = !strcmp(channel, "dev");
    }
    cJSON_Delete(json);
    return valid;
}

ota_target_t ota_request_target(const ota_request_t *request)
{
    ota_target_t target = {.generation = request->channel.generation};
    if (request->version[0]) {
        target.channel = request->channel.name;
        target.version = request->version;
    }
    return target;
}

bool ota_target_matches(const ota_target_t *target, bool dev, const char *latest,
                        uint32_t generation)
{
    if (!target) {
        return true;
    }
    if (target->generation && target->generation != generation) {
        return false;
    }
    if (!target->channel && !target->version) {
        return true;
    }
    return target->channel && target->version && target->version[0] &&
           !strcmp(target->channel, dev ? "dev" : "stable") && !strcmp(target->version, latest);
}

bool ota_image_matches(const char *project, const char *version, const char *expected_project,
                       const char *expected_version)
{
    return !strncmp(project, expected_project, 32) && !strncmp(version, expected_version, 32);
}

bool ota_release_parse(const char *json_text, const char *board_name, char *latest_version,
                       size_t version_len, char *download_url, size_t url_len)
{
    cJSON *json = cJSON_Parse(json_text);
    if (json == NULL) {
        ESP_LOGE(TAG, "Failed to parse JSON response");
        return false;
    }

    cJSON *tag_name = cJSON_GetObjectItem(json, "tag_name");
    if (tag_name == NULL || !cJSON_IsString(tag_name)) {
        ESP_LOGE(TAG, "tag_name not found in response");
        cJSON_Delete(json);
        return false;
    }

    snprintf(latest_version, version_len, "%s", tag_name->valuestring);

    cJSON *assets = cJSON_GetObjectItem(json, "assets");
    if (assets == NULL || !cJSON_IsArray(assets)) {
        ESP_LOGE(TAG, "assets not found in response");
        cJSON_Delete(json);
        return false;
    }

    bool found_binary = false;
    cJSON *asset = NULL;

    char target_binary[64];
    snprintf(target_binary, sizeof(target_binary), "esp32-photoframe-%s.bin", board_name);
    ESP_LOGI(TAG, "Searching for board-specific OTA binary: %s", target_binary);

    cJSON_ArrayForEach(asset, assets)
    {
        cJSON *name = cJSON_GetObjectItem(asset, "name");
        if (name && cJSON_IsString(name)) {
            const char *asset_name = name->valuestring;
            if (strcmp(asset_name, target_binary) == 0) {
                cJSON *browser_download_url = cJSON_GetObjectItem(asset, "browser_download_url");
                // Only https:// (plain http would carry firmware without TLS), and only an
                // address that fits the buffer (a cut-off one downloads nothing sensible)
                if (browser_download_url && cJSON_IsString(browser_download_url) &&
                    strncmp(browser_download_url->valuestring, "https://", 8) == 0 &&
                    strlen(browser_download_url->valuestring) < url_len) {
                    snprintf(download_url, url_len, "%s", browser_download_url->valuestring);
                    found_binary = true;
                    ESP_LOGI(TAG, "Found firmware binary: %s", asset_name);
                    break;
                }
            }
        }
    }

    cJSON_Delete(json);

    if (!found_binary) {
        ESP_LOGE(TAG, "No .bin file found in release assets");
        return false;
    }
    return true;
}

static bool dev_manifest_version(const char *version)
{
    if (version_is_dev(version)) {
        const char *hash = version + 4;
        size_t n = strspn(hash, "0123456789abcdef");
        return n >= 7 && hash[n] == '\0';
    }
    // On a tag build the web flasher serves a release on both channels.
    if (*version++ != 'v') {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        size_t n = strspn(version, "0123456789");
        if (!n || n > 9) {
            return false;
        }
        version += n;
        if (i != 2 && *version++ != '.') {
            return false;
        }
    }
    return *version == '\0';
}

bool ota_dev_parse(const char *json, const char *board, char *version, size_t version_len,
                   char *url, size_t url_len)
{
    char app[96];
    int len = snprintf(app, sizeof(app), "photoframe-firmware-%s-dev-app.bin", board);
    if (len < 0 || (size_t) len >= sizeof(app)) {
        return false;
    }

    cJSON *root = cJSON_Parse(json);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "version"));
    const cJSON *builds = cJSON_GetObjectItemCaseSensitive(root, "builds");
    bool found = false;
    if (name && strlen(name) < version_len && dev_manifest_version(name) && cJSON_IsArray(builds) &&
        cJSON_GetArraySize(builds) == 1) {
        const cJSON *parts =
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(builds, 0), "parts");
        const cJSON *part;
        cJSON_ArrayForEach(part, parts)
        {
            const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(part, "path"));
            const cJSON *offset = cJSON_GetObjectItemCaseSensitive(part, "offset");
            if (path && strcmp(path, app) == 0 && cJSON_IsNumber(offset) &&
                offset->valuedouble == 0x20000) {
                // Never follow arbitrary paths supplied by a manifest.
                len = snprintf(url, url_len, OTA_PAGES_URL "%s/%s", board, app);
                found = len > 0 && (size_t) len < url_len;
                if (found) {
                    memcpy(version, name, strlen(name) + 1);
                }
                break;
            }
        }
    }
    cJSON_Delete(root);
    return found;
}

bool ota_update_available(bool dev_channel, const char *current, const char *latest)
{
    if (version_is_dev(latest)) {
        return dev_channel && strcmp(current, latest) != 0;
    }
    return latest[0] && version_compare(current, latest) < 0;
}

bool ota_should_auto_install(bool automatic_check, const char *current, bool dev_channel,
                             bool auto_update_enabled, const char *latest_version,
                             const char *rolled_back_version)
{
    bool auto_install = automatic_check && auto_update_enabled &&
                        ota_update_available(dev_channel, current, latest_version);
    if (auto_install && !dev_channel && version_is_dev(current)) {
        // A Stable check must not replace a developer's test build at first boot.
        ESP_LOGI(TAG, "Not installing %s automatically over development build %s", latest_version,
                 current);
        auto_install = false;
    }
    if (auto_install && rolled_back_version[0] &&
        version_compare(latest_version, rolled_back_version) == 0) {
        ESP_LOGW(TAG, "Not installing %s automatically: this frame rolled back from it",
                 latest_version);
        auto_install = false;
    }
    return auto_install;
}

uint32_t ota_retry_delay_sec(int tries)
{
    static const uint32_t minutes[] = {15, 60, 6 * 60};
    if (tries >= 1 && tries <= (int) (sizeof(minutes) / sizeof(minutes[0]))) {
        return minutes[tries - 1] * 60;
    }
    return 24 * 60 * 60;
}

int ota_check_retry_sec(int tries, int elapsed_s)
{
    static const int waits[] = {1, 3};
    // A server that can't be reached takes 10 s to say so: no point in more
    if (tries < 1 || tries > (int) (sizeof(waits) / sizeof(waits[0])) || elapsed_s >= 6) {
        return 0;
    }
    return waits[tries - 1];
}

bool ota_battery_voltage_allows_auto_update(int mv, int min_mv)
{
    if (mv >= 0 && mv < min_mv) {
        ESP_LOGW(TAG, "Battery at %d mV, below %d mV: not updating automatically", mv, min_mv);
        return false;
    }
    return true;
}

bool ota_rolled_back_is_stale(const char *current_version, const char *rolled_back_version)
{
    // A stable boot after a failed Dev trial must remember the bad hash.
    return !version_is_dev(rolled_back_version) &&
           version_compare(current_version, rolled_back_version) > 0;
}

ota_trial_action_t ota_trial_decide(const char *running_label, const char *current,
                                    const char *from, const char *from_version, const char *version,
                                    bool (*has_invalid_partition)(void), bool ran,
                                    bool reset_was_crash, uint8_t *crashes)
{
    // Back where the update started after the trial firmware ran (the bootloader's or
    // the software rollback), or with the partition the bootloader marked invalid; the
    // same firmware flashed by hand, or an install cut off before its switch, has
    // neither.
    if (strcmp(running_label, from) == 0 && strcmp(current, from_version) == 0 &&
        (ran || has_invalid_partition())) {
        return OTA_TRIAL_ROLLED_BACK;
    }
    if (strcmp(running_label, from) == 0 || version_compare(current, version) != 0) {
        // Flashed by hand since, which ends the trial
        return OTA_TRIAL_DROP;
    }

    if (reset_was_crash && *crashes < UINT8_MAX) {
        (*crashes)++;
    }
    return *crashes < OTA_TRIAL_MAX_CRASHES ? OTA_TRIAL_CONTINUE : OTA_TRIAL_ROLL_BACK;
}

// Polls a second at a time, spending *timeout_s; false if the check is still
// running when it runs out
static bool wait_for_check(const ota_check_ops_t *ops, int *timeout_s)
{
    while (*timeout_s > 0 && ops->checking(ops->ctx)) {
        ops->wait_1s(ops->ctx);
        (*timeout_s)--;
    }
    return !ops->checking(ops->ctx);
}

ota_check_result_t ota_check_and_wait(const ota_check_ops_t *ops, int timeout_s)
{
    // A second check can't start alongside a running one, and a request just after
    // the frame woke would otherwise fail outright
    if (ops->checking(ops->ctx)) {
        if (!wait_for_check(ops, &timeout_s)) {
            return OTA_CHECK_TIMED_OUT;
        }
        if (!ops->failed(ops->ctx)) {
            return OTA_CHECK_DONE;
        }
    }

    if (!ops->start(ops->ctx)) {
        return OTA_CHECK_NOT_STARTED;
    }
    return wait_for_check(ops, &timeout_s) ? OTA_CHECK_DONE : OTA_CHECK_TIMED_OUT;
}

bool ota_check_automatic(const ota_check_ops_t *ops)
{
    // The last one: the running check ended after the first start was refused
    return ops->start(ops->ctx) || ops->join(ops->ctx) || ops->start(ops->ctx);
}

// Offsets in an ESP-IDF app image: a 24-byte image header, an 8-byte segment
// header, then esp_app_desc_t (magic, secure version, reserved, version[32],
// project_name[32])
#define IMAGE_MAGIC 0xE9
#define APP_DESC_OFFSET 32
#define APP_DESC_MAGIC 0xABCD5432u
#define APP_DESC_VERSION_OFFSET (APP_DESC_OFFSET + 16)
#define APP_DESC_PROJECT_OFFSET (APP_DESC_OFFSET + 48)
#define APP_DESC_FIELD_LEN 32

static void copy_field(char *out, size_t out_len, const uint8_t *field)
{
    size_t n = strnlen((const char *) field, APP_DESC_FIELD_LEN);
    if (out_len == 0) {
        return;
    }
    if (n >= out_len) {
        n = out_len - 1;
    }
    memcpy(out, field, n);
    out[n] = '\0';
}

ota_upload_image_t ota_upload_check_header(const uint8_t *buf, size_t len, const char *project,
                                           char *version, size_t version_len)
{
    if (len < OTA_UPLOAD_HEADER_LEN || buf[0] != IMAGE_MAGIC) {
        return OTA_UPLOAD_IMAGE_NOT_APP;
    }
    const uint8_t *m = buf + APP_DESC_OFFSET;
    uint32_t magic = m[0] | (m[1] << 8) | (m[2] << 16) | ((uint32_t) m[3] << 24);
    if (magic != APP_DESC_MAGIC) {
        return OTA_UPLOAD_IMAGE_NOT_APP;
    }
    char name[APP_DESC_FIELD_LEN + 1];
    copy_field(name, sizeof(name), buf + APP_DESC_PROJECT_OFFSET);
    if (strcmp(name, project) != 0) {
        return OTA_UPLOAD_IMAGE_OTHER_PROJECT;
    }
    copy_field(version, version_len, buf + APP_DESC_VERSION_OFFSET);
    return OTA_UPLOAD_IMAGE_OK;
}

void ota_board_scan_init(ota_board_scan_t *scan)
{
    memset(scan, 0, sizeof(*scan));
}

void ota_board_scan_feed(ota_board_scan_t *scan, const uint8_t *data, size_t len)
{
    static const char marker[] = OTA_BOARD_MARKER;
    for (size_t i = 0; i < len && !scan->board[0]; i++) {
        char c = (char) data[i];
        if (scan->in_name) {
            if (c == '\0') {
                // An empty name is the marker constant itself, not a board's
                if (scan->name_len) {
                    memcpy(scan->board, scan->name, scan->name_len);
                    scan->board[scan->name_len] = '\0';
                }
                scan->in_name = false;
                scan->matched = 0;
            } else if (scan->name_len + 1 < sizeof(scan->name)) {
                scan->name[scan->name_len++] = c;
            } else {
                scan->in_name = false;  // too long to be a board name
                scan->matched = 0;
            }
            continue;
        }
        // The marker's first character appears nowhere else in it, so a
        // mismatch can restart from this byte
        scan->matched = (c == marker[scan->matched]) ? scan->matched + 1 : (c == marker[0]);
        if (scan->matched == sizeof(marker) - 1) {
            scan->in_name = true;
            scan->name_len = 0;
        }
    }
}

bool ota_upload_board_ok(const char *image_board, const char *board)
{
    return image_board[0] == '\0' || strcmp(image_board, board) == 0;
}
