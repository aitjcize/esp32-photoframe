// In-memory NVS for host tests, following the ESP-IDF semantics the firmware
// relies on: a read-only open of a namespace never written fails with
// ESP_ERR_NVS_NOT_FOUND, a read with the wrong type does not find the key,
// a too-small string or blob buffer fails with ESP_ERR_NVS_INVALID_LENGTH, a
// NULL buffer reports the length needed, and keys are at most 15 characters.
#include "fake_nvs.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "nvs.h"

namespace
{

enum class Type { U8, I32, U32, I64, STR, BLOB };

struct Entry {
    Type type;
    std::vector<uint8_t> bytes;
};

struct Handle {
    std::string ns;
    bool writable;
};

std::map<std::string, std::map<std::string, Entry>> g_store;
std::map<nvs_handle_t, Handle> g_handles;
nvs_handle_t g_next_handle = 1;
esp_err_t g_open_error = ESP_OK;
esp_err_t g_commit_error = ESP_OK;
int g_writes = 0;
int g_writes_left = -1;

// Counts a write; false once power is gone
bool power_on()
{
    g_writes++;
    if (g_writes_left == 0) {
        return false;
    }
    if (g_writes_left > 0) {
        g_writes_left--;
    }
    return true;
}
std::string g_fail_get_str_key;
esp_err_t g_fail_get_str_error = ESP_OK;
std::string g_fail_get_blob_key;
esp_err_t g_fail_get_blob_error = ESP_OK;
std::string g_fail_set_blob_key;
esp_err_t g_fail_set_blob_error = ESP_OK;

Handle *find_handle(nvs_handle_t h)
{
    auto it = g_handles.find(h);
    return it == g_handles.end() ? nullptr : &it->second;
}

bool key_ok(const char *key)
{
    return key && strlen(key) < NVS_KEY_NAME_MAX_SIZE;
}

esp_err_t put(nvs_handle_t h, const char *key, Type type, const void *data, size_t len)
{
    Handle *handle = find_handle(h);
    if (!handle) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    if (!handle->writable) {
        return ESP_ERR_NVS_READ_ONLY;
    }
    if (!key_ok(key)) {
        return ESP_ERR_NVS_KEY_TOO_LONG;
    }
    if (!power_on()) {
        return ESP_OK;
    }
    const uint8_t *p = static_cast<const uint8_t *>(data);
    g_store[handle->ns][key] = Entry{type, std::vector<uint8_t>(p, p + len)};
    return ESP_OK;
}

const Entry *lookup(const std::string &ns, const std::string &key, Type type)
{
    auto ns_it = g_store.find(ns);
    if (ns_it == g_store.end()) {
        return nullptr;
    }
    auto it = ns_it->second.find(key);
    if (it == ns_it->second.end() || it->second.type != type) {
        return nullptr;
    }
    return &it->second;
}

esp_err_t get_fixed(nvs_handle_t h, const char *key, Type type, void *out, size_t len)
{
    Handle *handle = find_handle(h);
    if (!handle) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    if (!key_ok(key)) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    const Entry *e = lookup(handle->ns, key, type);
    if (!e) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    memcpy(out, e->bytes.data(), len);
    return ESP_OK;
}

esp_err_t get_var(nvs_handle_t h, const char *key, Type type, void *out, size_t *length)
{
    Handle *handle = find_handle(h);
    if (!handle) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    if (!key_ok(key)) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    const Entry *e = lookup(handle->ns, key, type);
    if (!e) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (out == nullptr) {
        *length = e->bytes.size();
        return ESP_OK;
    }
    if (*length < e->bytes.size()) {
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out, e->bytes.data(), e->bytes.size());
    *length = e->bytes.size();
    return ESP_OK;
}

template <typename T>
void put_direct(const std::string &ns, const std::string &key, Type type, const T &v)
{
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&v);
    g_store[ns][key] = Entry{type, std::vector<uint8_t>(p, p + sizeof(T))};
}

template <typename T>
bool get_direct(const std::string &ns, const std::string &key, Type type, T *out)
{
    const Entry *e = lookup(ns, key, type);
    if (!e) {
        return false;
    }
    memcpy(out, e->bytes.data(), sizeof(T));
    return true;
}

}  // namespace

extern "C" {

void fake_nvs_reset(void)
{
    g_store.clear();
    g_handles.clear();
    g_open_error = ESP_OK;
    g_commit_error = ESP_OK;
    g_fail_get_str_key.clear();
    g_fail_get_str_error = ESP_OK;
    g_fail_get_blob_key.clear();
    g_fail_get_blob_error = ESP_OK;
    g_fail_set_blob_key.clear();
    g_fail_set_blob_error = ESP_OK;
    g_writes = 0;
    g_writes_left = -1;
}

void fake_nvs_fail_open(esp_err_t err)
{
    g_open_error = err;
}

void fake_nvs_fail_commit(esp_err_t err)
{
    g_commit_error = err;
}

void fake_nvs_fail_set_blob(const char *key, esp_err_t err)
{
    g_fail_set_blob_key = key ? key : "";
    g_fail_set_blob_error = err;
}

void fake_nvs_fail_get_blob(const char *key, esp_err_t err)
{
    g_fail_get_blob_key = key ? key : "";
    g_fail_get_blob_error = err;
}

void fake_nvs_fail_get_str(const char *key, esp_err_t err)
{
    g_fail_get_str_key = key ? key : "";
    g_fail_get_str_error = err;
}

int fake_nvs_has(const char *ns, const char *key)
{
    auto ns_it = g_store.find(ns);
    return ns_it != g_store.end() && ns_it->second.count(key) > 0;
}

int fake_nvs_open_handles(void)
{
    return static_cast<int>(g_handles.size());
}

void fake_nvs_lose_power_after(int writes)
{
    g_writes_left = writes;
}

int fake_nvs_writes(void)
{
    return g_writes;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    if (g_open_error != ESP_OK) {
        return g_open_error;
    }
    if (!name || strlen(name) >= NVS_KEY_NAME_MAX_SIZE) {
        return ESP_ERR_NVS_INVALID_NAME;
    }
    if (open_mode == NVS_READONLY && g_store.find(name) == g_store.end()) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (open_mode == NVS_READWRITE) {
        g_store[name];  // a read-write open creates the namespace
    }
    nvs_handle_t h = g_next_handle++;
    g_handles[h] = Handle{name, open_mode == NVS_READWRITE};
    *out_handle = h;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    g_handles.erase(handle);
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    if (!find_handle(handle)) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    return g_commit_error;
}

esp_err_t nvs_flash_init(void)
{
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    Handle *h = find_handle(handle);
    if (!h) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    if (!h->writable) {
        return ESP_ERR_NVS_READ_ONLY;
    }
    if (g_store[h->ns].count(key) == 0) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (power_on()) {
        g_store[h->ns].erase(key);
    }
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle_t handle)
{
    Handle *h = find_handle(handle);
    if (!h) {
        return ESP_ERR_NVS_INVALID_HANDLE;
    }
    if (!h->writable) {
        return ESP_ERR_NVS_READ_ONLY;
    }
    g_store[h->ns].clear();
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value)
{
    return put(h, key, Type::U8, &value, sizeof(value));
}

esp_err_t nvs_set_i32(nvs_handle_t h, const char *key, int32_t value)
{
    return put(h, key, Type::I32, &value, sizeof(value));
}

esp_err_t nvs_set_u32(nvs_handle_t h, const char *key, uint32_t value)
{
    return put(h, key, Type::U32, &value, sizeof(value));
}

esp_err_t nvs_set_i64(nvs_handle_t h, const char *key, int64_t value)
{
    return put(h, key, Type::I64, &value, sizeof(value));
}

esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value)
{
    return put(h, key, Type::STR, value, strlen(value) + 1);
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t length)
{
    if (g_fail_set_blob_error != ESP_OK && key && g_fail_set_blob_key == key) {
        return g_fail_set_blob_error;
    }
    return put(h, key, Type::BLOB, value, length);
}

esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out)
{
    return get_fixed(h, key, Type::U8, out, sizeof(*out));
}

esp_err_t nvs_get_i32(nvs_handle_t h, const char *key, int32_t *out)
{
    return get_fixed(h, key, Type::I32, out, sizeof(*out));
}

esp_err_t nvs_get_u32(nvs_handle_t h, const char *key, uint32_t *out)
{
    return get_fixed(h, key, Type::U32, out, sizeof(*out));
}

esp_err_t nvs_get_i64(nvs_handle_t h, const char *key, int64_t *out)
{
    return get_fixed(h, key, Type::I64, out, sizeof(*out));
}

esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *length)
{
    if (key && g_fail_get_str_key == key) {
        return g_fail_get_str_error;
    }
    return get_var(h, key, Type::STR, out, length);
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *length)
{
    if (g_fail_get_blob_error != ESP_OK && key && g_fail_get_blob_key == key) {
        return g_fail_get_blob_error;
    }
    return get_var(h, key, Type::BLOB, out, length);
}

}  // extern "C"

void fake_nvs_put_u8(const std::string &ns, const std::string &key, uint8_t v)
{
    put_direct(ns, key, Type::U8, v);
}

void fake_nvs_put_i32(const std::string &ns, const std::string &key, int32_t v)
{
    put_direct(ns, key, Type::I32, v);
}

void fake_nvs_put_u32(const std::string &ns, const std::string &key, uint32_t v)
{
    put_direct(ns, key, Type::U32, v);
}

void fake_nvs_put_i64(const std::string &ns, const std::string &key, int64_t v)
{
    put_direct(ns, key, Type::I64, v);
}

void fake_nvs_put_str(const std::string &ns, const std::string &key, const std::string &v)
{
    g_store[ns][key] = Entry{Type::STR, std::vector<uint8_t>(v.begin(), v.end())};
    g_store[ns][key].bytes.push_back('\0');
}

void fake_nvs_erase(const std::string &ns, const std::string &key)
{
    g_store[ns].erase(key);
}

void fake_nvs_put_blob(const std::string &ns, const std::string &key, const std::vector<uint8_t> &v)
{
    g_store[ns][key] = Entry{Type::BLOB, v};
}

bool fake_nvs_get_str_value(const std::string &ns, const std::string &key, std::string *out)
{
    const Entry *e = lookup(ns, key, Type::STR);
    if (!e) {
        return false;
    }
    *out = std::string(reinterpret_cast<const char *>(e->bytes.data()));
    return true;
}

bool fake_nvs_get_u8_value(const std::string &ns, const std::string &key, uint8_t *out)
{
    return get_direct(ns, key, Type::U8, out);
}

bool fake_nvs_get_i32_value(const std::string &ns, const std::string &key, int32_t *out)
{
    return get_direct(ns, key, Type::I32, out);
}

bool fake_nvs_get_u32_value(const std::string &ns, const std::string &key, uint32_t *out)
{
    return get_direct(ns, key, Type::U32, out);
}

bool fake_nvs_get_i64_value(const std::string &ns, const std::string &key, int64_t *out)
{
    return get_direct(ns, key, Type::I64, out);
}

bool fake_nvs_get_blob_value(const std::string &ns, const std::string &key,
                             std::vector<uint8_t> *out)
{
    const Entry *e = lookup(ns, key, Type::BLOB);
    if (!e) {
        return false;
    }
    *out = e->bytes;
    return true;
}
