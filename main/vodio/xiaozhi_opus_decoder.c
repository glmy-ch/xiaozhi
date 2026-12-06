#include "xiaozhi_opus_decoder.h"
#include "common/common_types.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "vodio/xiaozhi_hard_codec.h"
#include "freertos/idf_additions.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "opus_dec";

esp_audio_dec_handle_t opus_dec_handle = NULL;

/* 解码与播放之间的 PCM 缓冲：16k/16bit 单声道约 2 秒，用来吸收网络抖动 */
#define PCM_RING_SIZE (64 * 1024)
/* 单次送给喇叭的块大小：640 字节 = 20ms @16k mono 16bit，比整块播更稳 */
#define PLAY_CHUNK_BYTES 640
/* 开播前先攒够这么多数据（约 256ms），避免一上来就断流 */
#define PREBUFFER_BYTES (8 * 1024)

static RingbufHandle_t s_pcm_ring = NULL;

/*==================== 解包与解码 ====================*/
static void decoder_task(void *arg)
{
    (void)arg;

    esp_audio_dec_out_frame_t output_pcm_frame = {0};
    output_pcm_frame.buffer = heap_caps_malloc(8 * 1024, MALLOC_CAP_SPIRAM);
    output_pcm_frame.len = 8 * 1024;
    if (output_pcm_frame.buffer == NULL)
    {
        ESP_LOGE(TAG, "decoder pcm buffer alloc failed");
        vTaskDelete(NULL);
    }

    esp_audio_dec_info_t dec_info = {0};

    while (1)
    {
        size_t to_decode_data_size = 0;
        void *to_decode_data_pointer = xRingbufferReceive(xiaozhi_websocket.decoder_in_ring_h,
                                                          &to_decode_data_size, portMAX_DELAY);
        if (to_decode_data_pointer == NULL || to_decode_data_size == 0)
        {
            continue;
        }

        esp_audio_dec_in_raw_t input_raw_frame = {
            .buffer = (uint8_t *)to_decode_data_pointer,
            .len = (uint32_t)to_decode_data_size,
        };

        /* 一个 ringbuf 项目里可能含多个 opus 包，循环解完 */
        while (input_raw_frame.len > 0)
        {
            output_pcm_frame.len = 8 * 1024;
            output_pcm_frame.decoded_size = 0;

            esp_audio_err_t ret = esp_opus_dec_decode(opus_dec_handle,
                                                      &input_raw_frame,
                                                      &output_pcm_frame,
                                                      &dec_info);
            if (ret != ESP_AUDIO_ERR_OK && ret != ESP_AUDIO_ERR_BUFF_NOT_ENOUGH)
            {
                ESP_LOGW(TAG, "decode failed: %d", ret);
                break;
            }

            if (output_pcm_frame.decoded_size > 0)
            {
                /* 诊断：每 20 帧打一次，确认解码这一步没卡住 */
                static uint32_t s_dec_ok = 0;
                s_dec_ok++;
                if ((s_dec_ok % 20) == 1)
                {
                    ESP_LOGI(TAG, "解码成功 %u 字节 PCM（累计 %u 帧）",
                             (unsigned)output_pcm_frame.decoded_size, (unsigned)s_dec_ok);
                }

                /* 绝不阻塞：PCM 队列满了就丢，丢一帧好过卡住解码任务 */
                if (xRingbufferSend(s_pcm_ring, output_pcm_frame.buffer,
                                    output_pcm_frame.decoded_size, 0) != pdTRUE)
                {
                    ESP_LOGW(TAG, "PCM 队列满，丢弃 %u 字节",
                             (unsigned)output_pcm_frame.decoded_size);
                }
            }

            if (input_raw_frame.consumed == 0)
            {
                break;
            }
            input_raw_frame.buffer += input_raw_frame.consumed;
            input_raw_frame.len -= input_raw_frame.consumed;
        }

        vRingbufferReturnItem(xiaozhi_websocket.decoder_in_ring_h, to_decode_data_pointer);
    }
}

/*==================== 播放 ====================*/
/* 单独任务负责按实时节奏喂喇叭：
   esp_codec_dev_write 是阻塞的，播 20ms 就占 20ms。
   和解码挤在同一个任务里时，解码会被拖住 → 上游丢帧 → 声音一卡一卡。 */
static void player_task(void *arg)
{
    (void)arg;

    bool prebuffered = false;

    while (1)
    {
        /* 开播前先攒够缓冲：没有余量的话，服务器发慢一点就会断流 */
        if (!prebuffered)
        {
            size_t free_sz = xRingbufferGetCurFreeSize(s_pcm_ring);
            size_t used = (free_sz <= PCM_RING_SIZE) ? (PCM_RING_SIZE - free_sz) : 0;
            if (used < PREBUFFER_BYTES)
            {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
            prebuffered = true;
            ESP_LOGI(TAG, "预缓冲完成 %u 字节，开始播放", (unsigned)used);
        }

        size_t play_len = 0;
        /* 200ms 取不到数据就认为断流，下次重新预缓冲 */
        void *pcm = xRingbufferReceiveUpTo(s_pcm_ring, &play_len,
                                           pdMS_TO_TICKS(200), PLAY_CHUNK_BYTES);
        if (pcm == NULL || play_len == 0)
        {
            prebuffered = false;
            continue;
        }

        /* 诊断：每 20 块打一次，确认播放任务确实在跑 */
        static uint32_t s_play_cnt = 0;
        s_play_cnt++;
        if ((s_play_cnt % 20) == 1)
        {
            ESP_LOGI(TAG, "播放第 %u 块，%u 字节", (unsigned)s_play_cnt, (unsigned)play_len);
        }

        /* 诊断：每秒打一次 PCM 队列水位，用来区分"供给不足"还是"消费过慢"
           水位长期接近 0 -> 服务器/网络供不上；接近满 -> 播放被拖住 */
        static int64_t s_last_level_us = 0;
        int64_t now_us = esp_timer_get_time();
        if (now_us - s_last_level_us > 1000000)
        {
            size_t free_sz = xRingbufferGetCurFreeSize(s_pcm_ring);
            size_t used = (free_sz <= PCM_RING_SIZE) ? (PCM_RING_SIZE - free_sz) : 0;
            ESP_LOGI(TAG, "PCM 水位 %u / %d 字节（约 %u ms）",
                     (unsigned)used, PCM_RING_SIZE,
                     (unsigned)(used / 32)); /* 16k mono 16bit: 32 字节 = 1ms */
            s_last_level_us = now_us;
        }

        xiaozhi_hard_codec_play((const uint8_t *)pcm, (uint32_t)play_len);
        vRingbufferReturnItem(s_pcm_ring, pcm);
    }
}

/*==================== 对外接口 ====================*/
void xiaozhi_opus_decoder_init(void)
{
    esp_opus_dec_cfg_t cfg = {
        .sample_rate = ESP_AUDIO_SAMPLE_RATE_16K, /* 输出采样率，输入按码流自动重采样 */
        .channel = ESP_AUDIO_MONO,
        .frame_duration = ESP_OPUS_DEC_FRAME_DURATION_60_MS,
        .self_delimited = false,
    };

    esp_audio_err_t ret = esp_opus_dec_open(&cfg, sizeof(cfg), &opus_dec_handle);
    if (ret != ESP_AUDIO_ERR_OK || opus_dec_handle == NULL)
    {
        ESP_LOGE(TAG, "esp_opus_dec_open failed: %d", ret);
        return;
    }

    if (s_pcm_ring == NULL)
    {
        s_pcm_ring = xRingbufferCreateWithCaps(PCM_RING_SIZE, RINGBUF_TYPE_BYTEBUF,
                                               MALLOC_CAP_SPIRAM);
        if (s_pcm_ring == NULL)
        {
            ESP_LOGE(TAG, "PCM 队列创建失败");
            return;
        }
    }

    /* 解码任务优先级略低：平时都阻塞在等数据 */
    /* 解码任务：libopus 解 60ms 帧要做 FFT，栈需求不小，8KB 会溢出，给 16KB */
    BaseType_t dec_ok = xTaskCreatePinnedToCore(decoder_task, "opus_decoder",
                                                16 * 1024, NULL, 5, NULL, 0);
    if (dec_ok != pdPASS)
    {
        ESP_LOGE(TAG, "解码任务创建失败：内部 RAM 不足");
        return;
    }
    /* 播放任务优先级略高：保证每 20ms 准时送出一块 */
    xTaskCreatePinnedToCore(player_task, "opus_player", 5 * 1024, NULL, 6, NULL, 1);

    ESP_LOGI(TAG, "opus 解码就绪：PCM 队列 %d KB，播放块 %d 字节",
             PCM_RING_SIZE / 1024, PLAY_CHUNK_BYTES);
}

/* 打断时清空两段缓冲：
   1. 还没解码的 opus 包（服务器往往已经连发了好几帧）
   2. 已解码但还没播的 PCM（不清的话 abort 之后还会继续响半秒）
   不清空的话，"打断"听起来像"延迟半秒才停"。 */
void xiaozhi_opus_decoder_flush(void)
{
    size_t n = 0;
    void *p = NULL;

    while ((p = xRingbufferReceive(xiaozhi_websocket.decoder_in_ring_h, &n, 0)) != NULL)
    {
        vRingbufferReturnItem(xiaozhi_websocket.decoder_in_ring_h, p);
    }

    while (s_pcm_ring != NULL && (p = xRingbufferReceive(s_pcm_ring, &n, 0)) != NULL)
    {
        vRingbufferReturnItem(s_pcm_ring, p);
    }

    ESP_LOGI(TAG, "音频缓冲已清空（打断）");
}
