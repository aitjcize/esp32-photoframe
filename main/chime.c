#include "chime.h"

#include <stdio.h>
#include <stdlib.h>

#include "audio_chime.h"
#include "chime_policy.h"
#include "chime_tone.h"
#include "config.h"
#include "config_manager.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "wav_header.h"

static const char *TAG = "chime";

#define CHIME_FILE_PATH FS_MOUNT_POINT "/chime.wav"
#define CHIME_MAX_MS 3000
// 3 s of 48 kHz stereo and room for the header chunks
#define CHIME_FILE_MAX_BYTES (WAV_MAX_RATE * 2 * 2 * CHIME_MAX_MS / 1000 + 8192)

static void *alloc_audio(size_t bytes)
{
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(bytes);
}

// ESP_ERR_NOT_FOUND when there is no usable chime.wav
static esp_err_t play_file(int volume)
{
    FILE *f = fopen(CHIME_FILE_PATH, "rb");
    if (f == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t *buf = alloc_audio(CHIME_FILE_MAX_BYTES);
    if (buf == NULL) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    size_t len = fread(buf, 1, CHIME_FILE_MAX_BYTES, f);
    fclose(f);

    wav_info_t info;
    wav_result_t parsed = wav_parse(buf, len, CHIME_MAX_MS, &info);
    esp_err_t ret = ESP_ERR_NOT_FOUND;
    if (parsed == WAV_OK) {
        size_t frames = info.data_bytes / (info.channels * sizeof(int16_t));
        ret = audio_chime_play_pcm((const int16_t *) (buf + info.data_offset), frames,
                                   info.channels, info.sample_rate, volume);
    } else {
        ESP_LOGW(TAG, "%s isn't a WAV the frame can play (%d); using the built-in chime",
                 CHIME_FILE_PATH, parsed);
    }
    free(buf);
    return ret;
}

void chime_play(void)
{
    int volume = chime_volume_clamp(config_manager_get_chime_volume());
    if (volume == 0) {
        return;
    }
    esp_err_t ret = play_file(volume);
    if (ret != ESP_ERR_NOT_FOUND) {
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Chime failed: %s", esp_err_to_name(ret));
        }
        return;
    }

    size_t frames = chime_tone_frames(CHIME_TONE_RATE);
    int16_t *pcm = alloc_audio(frames * sizeof(int16_t));
    if (pcm == NULL) {
        ESP_LOGW(TAG, "No memory for the chime");
        return;
    }
    chime_tone_render(pcm, frames, CHIME_TONE_RATE);
    ret = audio_chime_play_pcm(pcm, frames, 1, CHIME_TONE_RATE, volume);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Chime failed: %s", esp_err_to_name(ret));
    }
    free(pcm);
}
