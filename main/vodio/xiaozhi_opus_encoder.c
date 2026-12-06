
#include "xiaozhi_opus_encoder.h"
#include "esp_heap_caps.h"
#include <string.h>
#define TAG "xiaozhi_opus_encoder"
uint8_t *pcm_data_buffer = NULL;
uint8_t *opus_data = NULL;
int pcm_input_size = 0;
int opus_output_size = 0;
extern xiaozhi_websocket_t xiaozhi_websocket;
esp_audio_enc_handle_t enc_handle = NULL;
/* 初始化音频压缩器 */
void xiaozhi_opus_encoder_init()
{
    // 初始化配置
    esp_opus_enc_config_t opus_cfg = {
        .sample_rate = ESP_AUDIO_SAMPLE_RATE_16K,            // 使用16K采用率
        .channel = ESP_AUDIO_MONO,                           // 使用单声道
        .bits_per_sample = ESP_AUDIO_BIT16,                  // 使用16位采样
        .bitrate = 32000,                                    // 比特率
        .frame_duration = ESP_OPUS_ENC_FRAME_DURATION_60_MS, // 帧时长
        .application_mode = ESP_OPUS_ENC_APPLICATION_AUDIO,  // 应用模式
        .complexity = 5,
        .enable_dtx = false,
        .enable_vbr = false,
        .enable_fec = false,
    };
    esp_audio_err_t ret = esp_opus_enc_open(&opus_cfg, sizeof(opus_cfg), &enc_handle);
    if (ret != ESP_AUDIO_ERR_OK || enc_handle == NULL)
    {
        ESP_LOGE(TAG, "esp_opus_enc_open failed: %d", ret);
        return;
    }
    // 获取音频压缩的大小
    ret = esp_opus_enc_get_frame_size(enc_handle, &pcm_input_size, &opus_output_size);
    if (ret != ESP_AUDIO_ERR_OK)
    {
        ESP_LOGE(TAG, "get_frame_size failed: %d", ret);
        esp_opus_enc_close(enc_handle);
        enc_handle = NULL;
        return;
    }
    ESP_LOGI(TAG, "PCM input size: %d, Opus output size: %d", pcm_input_size, opus_output_size);
    // 创建encoder的两个小缓冲区
    pcm_data_buffer = heap_caps_malloc(pcm_input_size, MALLOC_CAP_SPIRAM);
    opus_data = heap_caps_malloc(opus_output_size, MALLOC_CAP_SPIRAM);
    if (pcm_data_buffer == NULL || opus_data == NULL)
    {
        ESP_LOGE(TAG, "encoder buffer alloc failed");
        return;
    }
    // 创建音频压缩任务
    xTaskCreatePinnedToCoreWithCaps(xiaozhi_opus_encoder_task, "opus_encoder", 32 * 1024, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM);
}

// 不停的在环形环形环形缓冲区中读取数据，然后进行压缩
void xiaozhi_opus_encoder_task(void *arg)
{
    while (1)
    {
        esp_audio_enc_in_frame_t in_frame = {
            .buffer = pcm_data_buffer,
            .len    = (uint32_t)pcm_input_size,
        };
        esp_audio_enc_out_frame_t out_frame = {
            .buffer = opus_data,
            .len    = (uint32_t)opus_output_size,
        };

        while (1)
        {
            /* 1. 攒够一整帧 PCM：环形缓冲区一次可能给不全，循环补齐 */
            size_t filled = 0;
            while (filled < (size_t)in_frame.len)
            {
                size_t read_size = 0;
                void *data_pointer = xRingbufferReceiveUpTo(xiaozhi_websocket.ringbuf_handle,
                                                            &read_size, portMAX_DELAY,
                                                            (size_t)in_frame.len - filled);
                if (data_pointer == NULL)
                {
                    continue; /* 超时或空包，重试 */
                }
                memcpy(pcm_data_buffer + filled, data_pointer, read_size);
                filled += read_size;
                vRingbufferReturnItem(xiaozhi_websocket.ringbuf_handle, data_pointer);
            }

            /* 2. 编码一帧；out_frame.len 是缓冲容量，每轮重置 */
            out_frame.len           = (uint32_t)opus_output_size;
            out_frame.encoded_bytes = 0;
            esp_audio_err_t ret = esp_opus_enc_process(enc_handle, &in_frame, &out_frame);
            if (ret != ESP_AUDIO_ERR_OK || out_frame.encoded_bytes == 0)
            {
                ESP_LOGW(TAG, "encode failed: %d", ret);
                continue;
            }

            /* 3. 压缩后的数据送进 websocket 发送缓冲区 */
            xRingbufferSend(xiaozhi_websocket.encoder_out_ring_h,
                            out_frame.buffer, out_frame.encoded_bytes, portMAX_DELAY);
        }
    }
}