#include "color_palette.h"

#include <string.h>

#include "board_hal.h"
#include "cJSON.h"
#include "config.h"
#include "display_type.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "color_palette";
static const char *NVS_KEY_PALETTE = "palette";

// Clients pick the nearest color, the first of equals: a missing ink that looks
// like black is never picked
static void pin_missing_inks(color_palette_t *palette)
{
    if (!display_type_is_gray(BOARD_HAL_DISPLAY_TYPE) &&
        !display_type_has_blue_green(BOARD_HAL_DISPLAY_TYPE)) {
        palette->blue = palette->green = palette->black;
    }
}

void color_palette_get_defaults(color_palette_t *palette)
{
    palette->black = (color_rgb_t){2, 2, 2};
    palette->white = (color_rgb_t){190, 200, 200};
    palette->yellow = (color_rgb_t){205, 202, 0};
    palette->red = (color_rgb_t){135, 19, 0};
    palette->blue = (color_rgb_t){5, 64, 158};
    palette->green = (color_rgb_t){39, 102, 60};
    // GC16 grayscale calibration, measured on the ED103TC2
    palette->gray_black_y = 0.009f;
    palette->gray_white_y = 0.65f;
    palette->gray_gamma = 1.42f;
    if (strcmp(BOARD_HAL_DISPLAY_TYPE, "bwry") == 0) {
        // Measured on the PicPak
        palette->black = (color_rgb_t){18, 20, 18};
        palette->white = (color_rgb_t){205, 206, 198};
        palette->yellow = (color_rgb_t){202, 174, 62};
        palette->red = (color_rgb_t){164, 63, 55};
    }
    pin_missing_inks(palette);
}

esp_err_t color_palette_init(void)
{
    ESP_LOGI(TAG, "Initializing color palette");
    return ESP_OK;
}

esp_err_t color_palette_save(const color_palette_t *palette)
{
    nvs_handle_t handle;
    esp_err_t err;

    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_set_blob(handle, NVS_KEY_PALETTE, palette, sizeof(color_palette_t));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Color palette saved to NVS");
        } else {
            ESP_LOGE(TAG, "Failed to commit NVS: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGE(TAG, "Failed to write palette to NVS: %s", esp_err_to_name(err));
    }

    nvs_close(handle);
    return err;
}

esp_err_t color_palette_load(color_palette_t *palette)
{
    nvs_handle_t handle;
    esp_err_t err;

    color_palette_get_defaults(palette);

    err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to open NVS for reading: %s, using defaults", esp_err_to_name(err));
        return ESP_OK;
    }

    size_t required_size = sizeof(color_palette_t);
    err = nvs_get_blob(handle, NVS_KEY_PALETTE, palette, &required_size);

    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Color palette not found in NVS, using defaults");
        color_palette_get_defaults(palette);
    } else {
        ESP_LOGI(TAG, "Color palette loaded from NVS");
        pin_missing_inks(palette);
    }

    return ESP_OK;
}

static void color_from_json(cJSON *obj, color_rgb_t *color)
{
    cJSON *component;
    if ((component = cJSON_GetObjectItem(obj, "r")) && cJSON_IsNumber(component))
        color->r = (uint8_t) component->valueint;
    if ((component = cJSON_GetObjectItem(obj, "g")) && cJSON_IsNumber(component))
        color->g = (uint8_t) component->valueint;
    if ((component = cJSON_GetObjectItem(obj, "b")) && cJSON_IsNumber(component))
        color->b = (uint8_t) component->valueint;
}

void color_palette_from_json(cJSON *json, color_palette_t *palette)
{
    cJSON *color;
    if ((color = cJSON_GetObjectItem(json, "black")))
        color_from_json(color, &palette->black);
    if ((color = cJSON_GetObjectItem(json, "white")))
        color_from_json(color, &palette->white);
    if ((color = cJSON_GetObjectItem(json, "yellow")))
        color_from_json(color, &palette->yellow);
    if ((color = cJSON_GetObjectItem(json, "red")))
        color_from_json(color, &palette->red);
    if ((color = cJSON_GetObjectItem(json, "blue")))
        color_from_json(color, &palette->blue);
    if ((color = cJSON_GetObjectItem(json, "green")))
        color_from_json(color, &palette->green);

    // GC16 grayscale calibration endpoints (relative luminance Y, 0..1).
    cJSON *item;
    if ((item = cJSON_GetObjectItem(json, "black_y")) && cJSON_IsNumber(item))
        palette->gray_black_y = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "white_y")) && cJSON_IsNumber(item))
        palette->gray_white_y = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "gamma")) && cJSON_IsNumber(item))
        palette->gray_gamma = (float) item->valuedouble;
    pin_missing_inks(palette);
}

static cJSON *color_to_json(const color_rgb_t *color)
{
    cJSON *obj = cJSON_CreateObject();
    if (obj) {
        cJSON_AddNumberToObject(obj, "r", color->r);
        cJSON_AddNumberToObject(obj, "g", color->g);
        cJSON_AddNumberToObject(obj, "b", color->b);
    }
    return obj;
}

char *color_palette_to_json(const color_palette_t *palette)
{
    cJSON *json = cJSON_CreateObject();
    if (!json) {
        return NULL;
    }

    if (display_type_is_gray(BOARD_HAL_DISPLAY_TYPE)) {
        // epaper-image-convert derives the 16-level ramp from these
        cJSON_AddNumberToObject(json, "black_y", palette->gray_black_y);
        cJSON_AddNumberToObject(json, "white_y", palette->gray_white_y);
        cJSON_AddNumberToObject(json, "gamma", palette->gray_gamma);
    } else {
        cJSON_AddItemToObject(json, "black", color_to_json(&palette->black));
        cJSON_AddItemToObject(json, "white", color_to_json(&palette->white));
        cJSON_AddItemToObject(json, "yellow", color_to_json(&palette->yellow));
        cJSON_AddItemToObject(json, "red", color_to_json(&palette->red));
        cJSON_AddItemToObject(json, "blue", color_to_json(&palette->blue));
        cJSON_AddItemToObject(json, "green", color_to_json(&palette->green));
    }

    char *json_str = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);

    return json_str;
}
