#include "processing_settings.h"

#include <stdio.h>
#include <string.h>

#include "board_hal.h"
#include "cJSON.h"
#include "config.h"
#include "display_type.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "processing_settings";

#define NVS_PROC_EXPOSURE_KEY "proc_exp"
#define NVS_PROC_SATURATION_KEY "proc_sat"
#define NVS_PROC_TONE_MODE_KEY "proc_tone"
#define NVS_PROC_CONTRAST_KEY "proc_cont"
#define NVS_PROC_STRENGTH_KEY "proc_str"
#define NVS_PROC_SHADOW_KEY "proc_shad"
#define NVS_PROC_HIGHLIGHT_KEY "proc_high"
#define NVS_PROC_MIDPOINT_KEY "proc_mid"
#define NVS_PROC_COLOR_METHOD_KEY "proc_col"
#define NVS_PROC_COMPRESS_DR_KEY "proc_cdr"
#define NVS_PROC_DITHER_ALGO_KEY "proc_dith"
#define NVS_PROC_SCALE_MODE_KEY "proc_smode"
#define NVS_PROC_BG_COLOR_KEY "proc_bgcol"

// The defaults are epaper-image-convert's presets over its default parameters
// (host_tests/fixtures/processing_presets.json, which the host and web UI tests
// check both sides against): balanced on a color panel, grayscale on a
// grayscale one
void processing_settings_get_defaults(processing_settings_t *settings)
{
    bool grayscale = display_type_is_gray(BOARD_HAL_DISPLAY_TYPE);
    settings->exposure = 1.0f;
    settings->saturation = grayscale ? 0.0f : 1.0f;
    snprintf(settings->tone_mode, sizeof(settings->tone_mode), "%s", "contrast");
    settings->contrast = grayscale ? 1.1f : 1.0f;
    settings->strength = 0.9f;
    settings->shadow_boost = 0.0f;
    settings->highlight_compress = 1.5f;
    settings->midpoint = 0.5f;
    snprintf(settings->color_method, sizeof(settings->color_method), "%s",
             grayscale ? "lab" : "rgb");
    snprintf(settings->dither_algorithm, sizeof(settings->dither_algorithm), "%s",
             "floyd-steinberg");
    settings->compress_dynamic_range = true;
    snprintf(settings->scale_mode, sizeof(settings->scale_mode), "%s", "cover");
    snprintf(settings->background_color, sizeof(settings->background_color), "%s", "white");
}

dither_algorithm_t processing_settings_get_dithering_algorithm(void)
{
    processing_settings_t settings;
    if (processing_settings_load(&settings) != ESP_OK) {
        processing_settings_get_defaults(&settings);
    }

    // Parse dithering algorithm string to enum
    if (strcmp(settings.dither_algorithm, "stucki") == 0) {
        return DITHER_STUCKI;
    } else if (strcmp(settings.dither_algorithm, "burkes") == 0) {
        return DITHER_BURKES;
    } else if (strcmp(settings.dither_algorithm, "sierra") == 0) {
        return DITHER_SIERRA;
    }

    return DITHER_FLOYD_STEINBERG;  // default
}

scale_mode_t processing_settings_get_scale_mode(void)
{
    processing_settings_t settings;
    if (processing_settings_load(&settings) != ESP_OK) {
        processing_settings_get_defaults(&settings);
    }

    if (strcmp(settings.scale_mode, "fit") == 0) {
        return SCALE_MODE_FIT;
    }
    return SCALE_MODE_COVER;  // default
}

void processing_settings_get_background_color(char *out, size_t out_size)
{
    processing_settings_t settings;
    if (processing_settings_load(&settings) != ESP_OK) {
        processing_settings_get_defaults(&settings);
    }
    snprintf(out, out_size, "%s", settings.background_color);
}

esp_err_t processing_settings_init(void)
{
    ESP_LOGI(TAG, "Processing settings initialized");
    return ESP_OK;
}

esp_err_t processing_settings_save(const processing_settings_t *settings)
{
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS for writing: %s", esp_err_to_name(err));
        return err;
    }

    // Save float values as uint32_t to avoid precision issues
    uint32_t exp_bits, sat_bits, cont_bits, str_bits, shad_bits, high_bits, mid_bits;
    memcpy(&exp_bits, &settings->exposure, sizeof(float));
    memcpy(&sat_bits, &settings->saturation, sizeof(float));
    memcpy(&cont_bits, &settings->contrast, sizeof(float));
    memcpy(&str_bits, &settings->strength, sizeof(float));
    memcpy(&shad_bits, &settings->shadow_boost, sizeof(float));
    memcpy(&high_bits, &settings->highlight_compress, sizeof(float));
    memcpy(&mid_bits, &settings->midpoint, sizeof(float));

    nvs_set_u32(nvs_handle, NVS_PROC_EXPOSURE_KEY, exp_bits);
    nvs_set_u32(nvs_handle, NVS_PROC_SATURATION_KEY, sat_bits);
    nvs_set_str(nvs_handle, NVS_PROC_TONE_MODE_KEY, settings->tone_mode);
    nvs_set_u32(nvs_handle, NVS_PROC_CONTRAST_KEY, cont_bits);
    nvs_set_u32(nvs_handle, NVS_PROC_STRENGTH_KEY, str_bits);
    nvs_set_u32(nvs_handle, NVS_PROC_SHADOW_KEY, shad_bits);
    nvs_set_u32(nvs_handle, NVS_PROC_HIGHLIGHT_KEY, high_bits);
    nvs_set_u32(nvs_handle, NVS_PROC_MIDPOINT_KEY, mid_bits);
    nvs_set_str(nvs_handle, NVS_PROC_COLOR_METHOD_KEY, settings->color_method);
    nvs_set_u8(nvs_handle, NVS_PROC_COMPRESS_DR_KEY, settings->compress_dynamic_range ? 1 : 0);
    nvs_set_str(nvs_handle, NVS_PROC_DITHER_ALGO_KEY, settings->dither_algorithm);
    nvs_set_str(nvs_handle, NVS_PROC_SCALE_MODE_KEY, settings->scale_mode);
    nvs_set_str(nvs_handle, NVS_PROC_BG_COLOR_KEY, settings->background_color);

    err = nvs_commit(nvs_handle);
    nvs_close(nvs_handle);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Processing settings saved to NVS");
    } else {
        ESP_LOGE(TAG, "Failed to commit NVS: %s", esp_err_to_name(err));
    }

    return err;
}

esp_err_t processing_settings_load(processing_settings_t *settings)
{
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to open NVS for reading, using defaults: %s", esp_err_to_name(err));
        processing_settings_get_defaults(settings);
        return err;
    }

    // Load with defaults as fallback
    processing_settings_get_defaults(settings);

    uint32_t exp_bits, sat_bits, cont_bits, str_bits, shad_bits, high_bits, mid_bits;

    if (nvs_get_u32(nvs_handle, NVS_PROC_EXPOSURE_KEY, &exp_bits) == ESP_OK) {
        memcpy(&settings->exposure, &exp_bits, sizeof(float));
    }
    if (nvs_get_u32(nvs_handle, NVS_PROC_SATURATION_KEY, &sat_bits) == ESP_OK) {
        memcpy(&settings->saturation, &sat_bits, sizeof(float));
    }

    size_t len = sizeof(settings->tone_mode);
    nvs_get_str(nvs_handle, NVS_PROC_TONE_MODE_KEY, settings->tone_mode, &len);

    if (nvs_get_u32(nvs_handle, NVS_PROC_CONTRAST_KEY, &cont_bits) == ESP_OK) {
        memcpy(&settings->contrast, &cont_bits, sizeof(float));
    }
    if (nvs_get_u32(nvs_handle, NVS_PROC_STRENGTH_KEY, &str_bits) == ESP_OK) {
        memcpy(&settings->strength, &str_bits, sizeof(float));
    }
    if (nvs_get_u32(nvs_handle, NVS_PROC_SHADOW_KEY, &shad_bits) == ESP_OK) {
        memcpy(&settings->shadow_boost, &shad_bits, sizeof(float));
    }
    if (nvs_get_u32(nvs_handle, NVS_PROC_HIGHLIGHT_KEY, &high_bits) == ESP_OK) {
        memcpy(&settings->highlight_compress, &high_bits, sizeof(float));
    }
    if (nvs_get_u32(nvs_handle, NVS_PROC_MIDPOINT_KEY, &mid_bits) == ESP_OK) {
        memcpy(&settings->midpoint, &mid_bits, sizeof(float));
    }

    len = sizeof(settings->color_method);
    nvs_get_str(nvs_handle, NVS_PROC_COLOR_METHOD_KEY, settings->color_method, &len);

    uint8_t compress_dr = 0;
    if (nvs_get_u8(nvs_handle, NVS_PROC_COMPRESS_DR_KEY, &compress_dr) == ESP_OK) {
        settings->compress_dynamic_range = (compress_dr != 0);
    }

    len = sizeof(settings->dither_algorithm);
    nvs_get_str(nvs_handle, NVS_PROC_DITHER_ALGO_KEY, settings->dither_algorithm, &len);

    len = sizeof(settings->scale_mode);
    nvs_get_str(nvs_handle, NVS_PROC_SCALE_MODE_KEY, settings->scale_mode, &len);

    len = sizeof(settings->background_color);
    nvs_get_str(nvs_handle, NVS_PROC_BG_COLOR_KEY, settings->background_color, &len);

    nvs_close(nvs_handle);

    return ESP_OK;
}

// A value that doesn't fit its field can't be one of the names it holds, so
// it is ignored rather than cut short; what's stored always ends in a NUL
static void copy_setting_string(char *dst, size_t size, const char *src)
{
    if (strlen(src) < size) {
        memcpy(dst, src, strlen(src) + 1);
    }
}

void processing_settings_from_json(cJSON *json, processing_settings_t *settings)
{
    cJSON *item;
    if ((item = cJSON_GetObjectItem(json, "exposure")) && cJSON_IsNumber(item))
        settings->exposure = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "saturation")) && cJSON_IsNumber(item))
        settings->saturation = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "toneMode")) && cJSON_IsString(item))
        copy_setting_string(settings->tone_mode, sizeof(settings->tone_mode), item->valuestring);
    if ((item = cJSON_GetObjectItem(json, "contrast")) && cJSON_IsNumber(item))
        settings->contrast = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "strength")) && cJSON_IsNumber(item))
        settings->strength = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "shadowBoost")) && cJSON_IsNumber(item))
        settings->shadow_boost = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "highlightCompress")) && cJSON_IsNumber(item))
        settings->highlight_compress = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "midpoint")) && cJSON_IsNumber(item))
        settings->midpoint = (float) item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "colorMethod")) && cJSON_IsString(item))
        copy_setting_string(settings->color_method, sizeof(settings->color_method),
                            item->valuestring);
    if ((item = cJSON_GetObjectItem(json, "compressDynamicRange")) && cJSON_IsBool(item))
        settings->compress_dynamic_range = cJSON_IsTrue(item);
    if ((item = cJSON_GetObjectItem(json, "ditherAlgorithm")) && cJSON_IsString(item))
        copy_setting_string(settings->dither_algorithm, sizeof(settings->dither_algorithm),
                            item->valuestring);
    if ((item = cJSON_GetObjectItem(json, "scaleMode")) && cJSON_IsString(item) &&
        (strcmp(item->valuestring, "cover") == 0 || strcmp(item->valuestring, "fit") == 0))
        snprintf(settings->scale_mode, sizeof(settings->scale_mode), "%s", item->valuestring);
    if ((item = cJSON_GetObjectItem(json, "backgroundColor")) && cJSON_IsString(item)) {
        // Allowlist: guarantees termination and rejects unsupported names
        // (the letterbox background is white or black only)
        static const char *bg_names[] = {"black", "white"};
        for (size_t i = 0; i < sizeof(bg_names) / sizeof(bg_names[0]); i++) {
            if (strcmp(item->valuestring, bg_names[i]) == 0) {
                snprintf(settings->background_color, sizeof(settings->background_color), "%s",
                         bg_names[i]);
                break;
            }
        }
    }
}

char *processing_settings_to_json(const processing_settings_t *settings)
{
    cJSON *json = cJSON_CreateObject();
    if (!json) {
        return NULL;
    }

    cJSON_AddNumberToObject(json, "exposure", settings->exposure);
    cJSON_AddNumberToObject(json, "saturation", settings->saturation);
    cJSON_AddStringToObject(json, "toneMode", settings->tone_mode);
    cJSON_AddNumberToObject(json, "contrast", settings->contrast);
    cJSON_AddNumberToObject(json, "strength", settings->strength);
    cJSON_AddNumberToObject(json, "shadowBoost", settings->shadow_boost);
    cJSON_AddNumberToObject(json, "highlightCompress", settings->highlight_compress);
    cJSON_AddNumberToObject(json, "midpoint", settings->midpoint);
    cJSON_AddStringToObject(json, "colorMethod", settings->color_method);
    cJSON_AddStringToObject(json, "ditherAlgorithm", settings->dither_algorithm);
    cJSON_AddBoolToObject(json, "compressDynamicRange", settings->compress_dynamic_range);
    cJSON_AddStringToObject(json, "scaleMode", settings->scale_mode);
    cJSON_AddStringToObject(json, "backgroundColor", settings->background_color);

    char *json_str = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);

    return json_str;
}
