// ES8311 playback for boards with CONFIG_HAS_AUDIO (the Waveshare
// PhotoPainter): the codec on the board's I2C bus, I2S standard mode, and an
// amplifier with an enable pin.

#include <stdbool.h>
#include <string.h>

#include "audio_chime.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !defined(BOARD_HAL_AUDIO_PA_PIN) || !defined(BOARD_HAL_AUDIO_DOUT_PIN)
#error "CONFIG_HAS_AUDIO is on, but this board's header has no BOARD_HAL_AUDIO_* pins"
#endif

static const char *TAG = "audio_chime";

// The ES8311's 7-bit address with CE low; esp_codec_dev takes it shifted
#define ES8311_ADDR_7BIT (ES8311_CODEC_DEFAULT_ADDR >> 1)
// Silence after the clip, so the DMA buffers drain before the amplifier goes off
#define TAIL_SILENCE_MS 120
#define WRITE_CHUNK_BYTES 4096

static void amp_hold_off(void)
{
    gpio_set_direction(BOARD_HAL_AUDIO_PA_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_HAL_AUDIO_PA_PIN, 0);
    gpio_hold_en(BOARD_HAL_AUDIO_PA_PIN);
}

esp_err_t audio_chime_play_pcm(const int16_t *samples, size_t frames, int channels,
                               uint32_t sample_rate, int volume)
{
    if (samples == NULL || frames == 0 || channels < 1 || channels > 2 || volume <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    i2c_master_bus_handle_t bus = NULL;
    if (i2c_master_get_bus_handle(BOARD_HAL_AUDIO_I2C_PORT, &bus) != ESP_OK || bus == NULL) {
        ESP_LOGW(TAG, "No I2C bus for the codec");
        return ESP_ERR_INVALID_STATE;
    }
    if (i2c_master_probe(bus, ES8311_ADDR_7BIT, 50) != ESP_OK) {
        ESP_LOGW(TAG, "ES8311 not answering at 0x%02x; no chime", ES8311_ADDR_7BIT);
        return ESP_ERR_NOT_FOUND;
    }

    // Released from the hold of the last playback; the codec turns it on
    gpio_hold_dis(BOARD_HAL_AUDIO_PA_PIN);

    esp_err_t ret = ESP_FAIL;
    i2s_chan_handle_t tx = NULL;
    bool tx_enabled = false;
    const audio_codec_data_if_t *data_if = NULL;
    const audio_codec_ctrl_if_t *ctrl_if = NULL;
    const audio_codec_gpio_if_t *gpio_if = NULL;
    const audio_codec_if_t *codec_if = NULL;
    esp_codec_dev_handle_t dev = NULL;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &tx, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "No I2S channel");
        goto out;
    }
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, channels == 1 ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = BOARD_HAL_AUDIO_MCLK_PIN,
                .bclk = BOARD_HAL_AUDIO_BCLK_PIN,
                .ws = BOARD_HAL_AUDIO_WS_PIN,
                .dout = BOARD_HAL_AUDIO_DOUT_PIN,
                .din = I2S_GPIO_UNUSED,
            },
    };
    if (i2s_channel_init_std_mode(tx, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "I2S setup failed");
        goto out;
    }
    // esp_codec_dev disables the channel before reconfiguring it on open, and
    // again on close; enabled here so its first disable has something to do
    tx_enabled = i2s_channel_enable(tx) == ESP_OK;

    audio_codec_i2s_cfg_t i2s_cfg = {.port = I2S_NUM_0, .tx_handle = tx};
    data_if = audio_codec_new_i2s_data(&i2s_cfg);
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BOARD_HAL_AUDIO_I2C_PORT,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = bus,
    };
    ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    gpio_if = audio_codec_new_gpio();
    if (data_if == NULL || ctrl_if == NULL || gpio_if == NULL) {
        ESP_LOGE(TAG, "Codec interfaces failed");
        goto out;
    }

    es8311_codec_cfg_t es_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = BOARD_HAL_AUDIO_PA_PIN,
        .use_mclk = true,
        .hw_gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3},
    };
    codec_if = es8311_codec_new(&es_cfg);
    if (codec_if == NULL) {
        ESP_LOGE(TAG, "ES8311 setup failed");
        goto out;
    }
    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    dev = esp_codec_dev_new(&dev_cfg);
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = sample_rate,
        .channel = (uint8_t) channels,
        .bits_per_sample = 16,
    };
    if (dev == NULL || esp_codec_dev_open(dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Codec open failed");
        goto out;
    }
    esp_codec_dev_set_out_vol(dev, volume > 100 ? 100 : volume);

    ESP_LOGI(TAG, "Playing %u frames, %d ch, %lu Hz, volume %d", (unsigned) frames, channels,
             (unsigned long) sample_rate, volume);
    const uint8_t *p = (const uint8_t *) samples;
    size_t left = frames * (size_t) channels * sizeof(int16_t);
    ret = ESP_OK;
    while (left > 0) {
        size_t n = left < WRITE_CHUNK_BYTES ? left : WRITE_CHUNK_BYTES;
        if (esp_codec_dev_write(dev, (void *) p, (int) n) != ESP_CODEC_DEV_OK) {
            ESP_LOGW(TAG, "Codec write failed");
            ret = ESP_FAIL;
            break;
        }
        p += n;
        left -= n;
    }
    if (ret == ESP_OK) {
        static uint8_t silence[WRITE_CHUNK_BYTES];
        size_t tail = (size_t) sample_rate * channels * 2 * TAIL_SILENCE_MS / 1000;
        while (tail > 0) {
            size_t n = tail < sizeof(silence) ? tail : sizeof(silence);
            esp_codec_dev_write(dev, silence, (int) n);
            tail -= n;
        }
    }

out:
    if (dev != NULL) {
        esp_codec_dev_close(dev);  // leaves the I2S channel disabled
        esp_codec_dev_delete(dev);
        tx_enabled = false;
    }
    if (codec_if != NULL) {
        audio_codec_delete_codec_if(codec_if);
    }
    if (ctrl_if != NULL) {
        audio_codec_delete_ctrl_if(ctrl_if);
    }
    if (gpio_if != NULL) {
        audio_codec_delete_gpio_if(gpio_if);
    }
    if (data_if != NULL) {
        audio_codec_delete_data_if(data_if);
    }
    if (tx != NULL) {
        if (tx_enabled) {
            i2s_channel_disable(tx);
        }
        i2s_del_channel(tx);
    }
    amp_hold_off();
    return ret;
}
