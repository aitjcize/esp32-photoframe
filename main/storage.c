#include "storage.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "config_manager.h"
#include "esp_err.h"
#include "esp_log.h"

#ifdef CONFIG_HAS_SDCARD
#include "esp_vfs_fat.h"
#include "sdcard.h"
#endif

#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
#include "esp_littlefs.h"
#include "esp_partition.h"
#endif

#include <sys/stat.h>

#include "album_manager.h"
#include "memfs.h"
#include "utils.h"

static const char *TAG = "storage";
static storage_type_t current_storage_type = STORAGE_TYPE_NONE;

#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
static esp_err_t register_littlefs(bool grow_on_mount)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path = FS_MOUNT_POINT,
        .partition_label = LITTLEFS_PARTITION_LABEL,
        .format_if_mount_failed = true,
        .dont_mount = false,
        .grow_on_mount = grow_on_mount,
    };

    esp_err_t ret = esp_vfs_littlefs_register(&conf);

    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount or format filesystem");
        } else if (ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Failed to find LittleFS partition");
        } else {
            ESP_LOGE(TAG, "Failed to initialize LittleFS (%s)", esp_err_to_name(ret));
        }
    }
    return ret;
}

static esp_err_t mount_littlefs(void)
{
    ESP_LOGI(TAG, "Initializing LittleFS");

    esp_err_t ret = register_littlefs(false);
    if (ret != ESP_OK) {
        return ret;
    }

    // A reflash to a different partition layout (storage reaches the end of flash since
    // v2.19.0) keeps the old filesystem, and the mount autodetects its size. Grow a smaller
    // one in place; littlefs can't shrink (lfs_fs_grow asserts), so reformat a larger one.
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, LITTLEFS_PARTITION_LABEL);
    size_t fs_size = 0, fs_used = 0;
    if (partition != NULL &&
        esp_littlefs_info(LITTLEFS_PARTITION_LABEL, &fs_size, &fs_used) == ESP_OK &&
        fs_size != partition->size) {
        esp_vfs_littlefs_unregister(LITTLEFS_PARTITION_LABEL);
        if (fs_size < partition->size) {
            ESP_LOGI(TAG, "Growing filesystem to fill partition: %u -> %u bytes",
                     (unsigned) fs_size, (unsigned) partition->size);
            ret = register_littlefs(true);
            if (ret != ESP_OK) {
                // A failed grow must not take out otherwise-usable storage
                ESP_LOGW(TAG, "Grow failed; mounting at the current size");
                ret = register_littlefs(false);
            }
        } else {
            ESP_LOGW(TAG, "Filesystem (%u bytes) exceeds partition (%u bytes), reformatting",
                     (unsigned) fs_size, (unsigned) partition->size);
            esp_littlefs_format(LITTLEFS_PARTITION_LABEL);
            ret = register_littlefs(false);
        }
        if (ret != ESP_OK) {
            return ret;
        }
    }

    size_t total = 0, used = 0;
    ret = esp_littlefs_info(LITTLEFS_PARTITION_LABEL, &total, &used);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get LittleFS partition information (%s)", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "LittleFS Partition size: total: %d, used: %d", total, used);
    }

    return ESP_OK;
}
#endif

esp_err_t storage_init(void)
{
    esp_err_t ret = ESP_OK;

#ifdef CONFIG_HAS_SDCARD
    // board_hal_init mounts the SD card
    if (sdcard_is_mounted()) {
        ESP_LOGI(TAG, "SD Card storage is active");
        current_storage_type = STORAGE_TYPE_SDCARD;
        return ESP_OK;
    }

    ESP_LOGW(TAG, "SD Card not mounted. Attempting fallback...");
#endif

#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
    if (mount_littlefs() == ESP_OK) {
        ESP_LOGI(TAG, "LittleFS storage is active");
        current_storage_type = STORAGE_TYPE_LITTLEFS;
        return ESP_OK;
    }
#endif

    ESP_LOGW(TAG, "No persistent storage available, mounting MemFS at %s", FS_MOUNT_POINT);
    ret = memfs_mount(FS_MOUNT_POINT, 10);
    if (ret == ESP_OK) {
        current_storage_type = STORAGE_TYPE_MEMFS;
    } else {
        ESP_LOGE(TAG, "Failed to mount MemFS fallback!");
    }

    return ret;
}

storage_type_t storage_get_type(void)
{
    return current_storage_type;
}

bool storage_get_space(uint64_t *total, uint64_t *free_bytes)
{
#ifdef CONFIG_HAS_SDCARD
    if (current_storage_type == STORAGE_TYPE_SDCARD) {
        uint64_t t = 0, f = 0;
        if (esp_vfs_fat_info(FS_MOUNT_POINT, &t, &f) != ESP_OK) {
            return false;
        }
        *total = t;
        *free_bytes = f;
        return true;
    }
#endif
#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
    if (current_storage_type == STORAGE_TYPE_LITTLEFS) {
        size_t t = 0, u = 0;
        if (esp_littlefs_info(LITTLEFS_PARTITION_LABEL, &t, &u) != ESP_OK) {
            return false;
        }
        *total = t;
        *free_bytes = t > u ? t - u : 0;
        return true;
    }
#endif
    return false;
}

bool storage_has_persistent_storage(void)
{
    return current_storage_type == STORAGE_TYPE_SDCARD ||
           current_storage_type == STORAGE_TYPE_LITTLEFS;
}

void storage_unmount(void)
{
#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
    if (current_storage_type == STORAGE_TYPE_LITTLEFS) {
        ESP_LOGI(TAG, "Unmounting LittleFS before deep sleep");
        esp_vfs_littlefs_unregister(LITTLEFS_PARTITION_LABEL);
    }
#endif
}

esp_err_t storage_format(void)
{
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;

    switch (current_storage_type) {
#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
    case STORAGE_TYPE_LITTLEFS:
        ESP_LOGW(TAG, "Formatting LittleFS partition...");
        esp_vfs_littlefs_unregister(LITTLEFS_PARTITION_LABEL);
        ret = esp_littlefs_format(LITTLEFS_PARTITION_LABEL);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to format LittleFS: %s", esp_err_to_name(ret));
            mount_littlefs();
            return ret;
        }
        ESP_LOGI(TAG, "LittleFS formatted successfully, remounting...");
        ret = mount_littlefs();
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to remount LittleFS after format");
            return ret;
        }
        break;
#endif
#ifdef CONFIG_HAS_SDCARD
    case STORAGE_TYPE_SDCARD:
        // Stays mounted; only the filesystem is reinitialised as FAT32
        ret = sdcard_format();
        if (ret != ESP_OK) {
            return ret;
        }
        break;
#endif
    default:
        ESP_LOGE(TAG, "Format not supported for current storage type (%d)", current_storage_type);
        return ESP_ERR_NOT_SUPPORTED;
    }

    mkdir(IMAGE_DIRECTORY, 0775);
    album_manager_ensure_default_album();

    ESP_LOGI(TAG, "Storage format complete");
    return ESP_OK;
}

esp_err_t storage_read_wifi_credentials(char *ssid, char *password)
{
#ifdef CONFIG_HAS_SDCARD
    if (!sdcard_is_mounted()) {
        return ESP_ERR_NOT_FOUND;
    }

    // Safest location (config folder) first
    const char *paths[] = {FS_MOUNT_POINT "/config/wifi.txt", FS_MOUNT_POINT "/wifi.txt", NULL};

    FILE *f = NULL;
    for (int i = 0; paths[i] != NULL; i++) {
        f = fopen(paths[i], "r");
        if (f) {
            ESP_LOGI(TAG, "Found WiFi credentials file at: %s", paths[i]);
            break;
        }
    }

    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }

    char line[128];
    int line_num = 0;

    while (fgets(line, sizeof(line), f) != NULL && line_num < 3) {
        line[strcspn(line, "\r\n")] = 0;

        if (strlen(line) == 0 || line[0] == '#') {
            continue;
        }

        switch (line_num) {
        case 0:  // SSID
            strncpy(ssid, line, WIFI_SSID_MAX_LEN - 1);
            ssid[WIFI_SSID_MAX_LEN - 1] = '\0';
            break;
        case 1:  // Password
            strncpy(password, line, WIFI_PASS_MAX_LEN - 1);
            password[WIFI_PASS_MAX_LEN - 1] = '\0';
            break;
        case 2:  // Device name (optional)
            config_manager_set_device_name(line);
            ESP_LOGI(TAG, "Loaded Device Name from SD: %s", line);
            break;
        }
        line_num++;
    }
    fclose(f);

    if (line_num >= 2) {
        ESP_LOGI(TAG, "Successfully read WiFi credentials from SD card");
        return ESP_OK;
    } else {
        ESP_LOGE(TAG, "Invalid wifi.txt format on SD card");
        return ESP_ERR_INVALID_ARG;
    }
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
