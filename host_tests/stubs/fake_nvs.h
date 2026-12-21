// Test hooks for the in-memory NVS (fake_nvs.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Forget every namespace and key, and every injected failure
void fake_nvs_reset(void);
// Make every nvs_open fail with this error (ESP_OK to stop)
void fake_nvs_fail_open(esp_err_t err);
// Make nvs_commit fail with this error (ESP_OK to stop)
void fake_nvs_fail_commit(esp_err_t err);
// Make every nvs_get_str on this key fail with this error (NULL key to stop)
void fake_nvs_fail_get_str(const char *key, esp_err_t err);
// Whether the key exists in the namespace (any type)
int fake_nvs_has(const char *ns, const char *key);
// nvs_get_blob() on `key` fails with err; ESP_OK stops it
void fake_nvs_fail_get_blob(const char *key, esp_err_t err);
// nvs_set_blob() on `key` fails with err; ESP_OK stops it
void fake_nvs_fail_set_blob(const char *key, esp_err_t err);
// Handles opened and not yet closed
int fake_nvs_open_handles(void);
// Power fails after this many more writes (sets and erases): later ones
// report success but change nothing. -1 to stop.
void fake_nvs_lose_power_after(int writes);
// Writes made since the last reset
int fake_nvs_writes(void);

#ifdef __cplusplus
}

#include <string>
#include <vector>

// Seed and read values directly, bypassing handles and modes
void fake_nvs_put_u8(const std::string &ns, const std::string &key, uint8_t v);
void fake_nvs_put_i32(const std::string &ns, const std::string &key, int32_t v);
void fake_nvs_put_u32(const std::string &ns, const std::string &key, uint32_t v);
void fake_nvs_put_i64(const std::string &ns, const std::string &key, int64_t v);
void fake_nvs_put_str(const std::string &ns, const std::string &key, const std::string &v);
// Removes a key as another firmware would, behind the code's back
void fake_nvs_erase(const std::string &ns, const std::string &key);
void fake_nvs_put_blob(const std::string &ns, const std::string &key,
                       const std::vector<uint8_t> &v);
bool fake_nvs_get_str_value(const std::string &ns, const std::string &key, std::string *out);
bool fake_nvs_get_u8_value(const std::string &ns, const std::string &key, uint8_t *out);
bool fake_nvs_get_i32_value(const std::string &ns, const std::string &key, int32_t *out);
bool fake_nvs_get_u32_value(const std::string &ns, const std::string &key, uint32_t *out);
bool fake_nvs_get_i64_value(const std::string &ns, const std::string &key, int64_t *out);
bool fake_nvs_get_blob_value(const std::string &ns, const std::string &key,
                             std::vector<uint8_t> *out);
#endif
