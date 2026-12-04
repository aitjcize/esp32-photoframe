#include "panel_hint.h"

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "panel_hint";

static const esp_partition_t *find_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "panel");
}

bool panel_hint_read(char *id, size_t id_len)
{
    const esp_partition_t *part = find_partition();
    if (!part) {
        return false;
    }
    uint8_t buf[64];
    if (esp_partition_read(part, 0, buf, sizeof(buf)) != ESP_OK) {
        return false;
    }
    if (!panel_hint_parse(buf, sizeof(buf), id, id_len)) {
        return false;
    }
    ESP_LOGI(TAG, "The web flasher says the panel is %s", id);
    return true;
}

void panel_hint_clear(void)
{
    const esp_partition_t *part = find_partition();
    if (!part) {
        return;
    }
    esp_err_t err = esp_partition_erase_range(part, 0, part->erase_size);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Couldn't clear the flasher's panel: %s", esp_err_to_name(err));
    }
}
