#pragma once
// Minimal esp_codec_dev surface used by main/audio.cpp, backed by WinMM (sim_audio_dev.cpp).
#include <stdint.h>

typedef void* esp_codec_dev_handle_t;

#define ESP_CODEC_DEV_OK 0
#define ESP_CODEC_DEV_DRV_ERR -1

#ifdef __cplusplus
extern "C" {
#endif
int esp_codec_dev_write(esp_codec_dev_handle_t dev, void* data, int len);  // blocks like I2S
int esp_codec_dev_read(esp_codec_dev_handle_t dev, void* data, int len);   // blocks like I2S
int esp_codec_dev_set_out_vol(esp_codec_dev_handle_t dev, int volume);
#ifdef __cplusplus
}
#endif
