#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "vodio/xiaozhi_sr.h"
#include "common/common_types.h"
#include "internet/xiaozhi_talk.h"
#define TAG "xiaozhi_sr"
extern xiaozhi_websocket_t xiaozhi_websocket;
const esp_afe_sr_iface_t *afe_handle = NULL;
esp_afe_sr_data_t *afe_data = NULL;
void xiaozhi_current_vad_state_tast(void)
{
   ESP_LOGI(TAG, "检测到状态发生改变当前状态为：%s", xiaozhi_websocket.current_vad_state == VAD_SPEECH ? "唤醒" : "未唤醒");
}
/*===============================================创建所有的环形环形缓冲区===========================================*/
void xiaozhi_sr_create_ringbuffer(void)
{
   // 麦克风 PCM 流：用 BYTEBUF，编码器按需要多少取多少（ReceiveUpTo）
   xiaozhi_websocket.ringbuf_handle = xRingbufferCreateWithCaps(8 * 1024, RINGBUF_TYPE_BYTEBUF, MALLOC_CAP_SPIRAM);

   /* 下面两条必须用 NOSPLIT：BYTEBUF 不保留消息边界，
      连续多发几个 opus 包会被一次 Receive 合并成一大块，
      opus 解码器收到 1473 字节这种"多包拼接"就会直接返回 OPUS_BAD_ARG(-4)。 */

   // 编码器输出的 opus 包：一个包一个 item，上传时才不会把多帧拼成一帧
   xiaozhi_websocket.encoder_out_ring_h = xRingbufferCreateWithCaps(16 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
   // 服务器下发的 opus 包：同样一个包一个 item，解码器才能逐包处理
   xiaozhi_websocket.decoder_in_ring_h = xRingbufferCreateWithCaps(16 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
}
void xiaozhi_sr_init(void)
{
   xiaozhi_websocket.vad_channged_callback = xiaozhi_current_vad_state_tast;
   // 0 初始化
   xiaozhi_hard_codec_init();
   // 1.初始化sr模型
   srmodel_list_t *models = esp_srmodel_init("model");
   // 2.初始化配置 1.模型 2.类型 3.模式
   afe_config_t *afe_config = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_HIGH_PERF);
   // 3.配置模型的参数
   // 关闭一些用不上的配置
   afe_config->aec_init = false;
   afe_config->ns_init = false;
   afe_config->se_init = false;
   // 设置VAD参数
   afe_config->vad_min_noise_ms = 500;  // 设备等待的时间
   afe_config->vad_min_speech_ms = 128; // 设备说话的时间
   afe_config->vad_mode = VAD_MODE_1;

   // 唤醒灵敏度：单麦克风必须用 DET_MODE_95；2CH 版本需要双通道数据才会触发
   afe_config->wakenet_mode = DET_MODE_95;
   // 分配更多内存到外部sram里
   afe_config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
   // 获取句柄
   afe_handle = esp_afe_handle_from_config(afe_config);
   // 创建实例
   afe_data = afe_handle->create_from_config(afe_config);
   // 创建2个任务，用于喂数据和取数据（feed 的栈放 PSRAM，省内部 RAM）
   xTaskCreatePinnedToCoreWithCaps(xiaozhi_sr_feed_task, "feed", 8 * 1024, (void *)afe_data, 5, NULL, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
   xTaskCreatePinnedToCore(xiaozhi_sr_fetch_task, "detect", 4 * 1024, (void *)afe_data, 5, NULL, 1);
}

/*向模型喂入数据*/
void xiaozhi_sr_feed_task(void *arg)
{
   // 根据模型的配置信息获取一次需要喂采样点的数据，
   int feed_chunksize = afe_handle->get_feed_chunksize(afe_data);
   // 获取该模型需要几个声道的数据
   int feed_channel_num = afe_handle->get_channel_num(afe_data);
   // 从堆里分配一个空间 当作喂数据的缓冲区
   int feed_bytes = feed_chunksize * feed_channel_num * sizeof(int16_t);
   int16_t *feed_buffer = malloc(feed_bytes);
   if (feed_buffer == NULL)
   {
      ESP_LOGE(TAG, "feed buffer alloc failed");
      vTaskDelete(NULL);
   }
   // 喂数据 需要不停的喂数据
   while (1)
   {
      // 从es8311里获取数据
      esp_err_t ret = xiaozhi_hard_codec_record((uint8_t *)feed_buffer, feed_bytes);
      if (ret != ESP_OK)
      {
         /* 采集失败时必须让出 CPU：优先级 5 的空转会饿死 IDLE，
            5 秒后 Task Watchdog 判定系统卡死 -> 重启（rst:0x8） */
         vTaskDelay(pdMS_TO_TICKS(10));
         continue;
      }
      // 5.把数据喂到模型里
      afe_handle->feed(afe_data, feed_buffer);
   }
}
/*从模型中读取数据*/
void xiaozhi_sr_fetch_task(void *arg)
{
   while (1)
   {
      // 从模型中获取结果
      afe_fetch_result_t *result = afe_handle->fetch(afe_data);
      // 处理数据
      int16_t *processed_audio = result->data;
      (void)processed_audio; // 目前只关心 VAD / 唤醒状态，音频数据暂未使用
      // 3. 有没有人声
      vad_state_t vad_state = result->vad_state;
      // 4. 有没有提示词
      wakenet_state_t wakenet_state = result->wakeup_state;

      /* 只在状态变化时打印，避免每 32ms 刷一行把串口冲爆、也把有用信息冲没 */
      static wakenet_state_t s_last_wakenet = WAKENET_NO_DETECT;
      static vad_state_t s_last_vad = VAD_SILENCE;
      if (wakenet_state != s_last_wakenet || vad_state != s_last_vad)
      {
         ESP_LOGI(TAG, "wake=%d vad=%d size=%d",
                  (int)wakenet_state, (int)vad_state, (int)result->data_size);
         s_last_wakenet = wakenet_state;
         s_last_vad = vad_state;
      }

      /* VAD 边沿驱动对话状态机：
         人声开始 -> 发 listen start，人声结束 -> 发 listen stop。
         注意用独立的 prev 变量，不要复用下面日志用的 s_last_vad（那块已经更新过了）。 */
      static vad_state_t s_prev_vad = VAD_SILENCE;
      if (vad_state != s_prev_vad)
      {
         if (vad_state == VAD_SPEECH)
         {
            xiaozhi_talk_on_speech_start();
         }
         else
         {
            xiaozhi_talk_on_speech_end();
         }
         s_prev_vad = vad_state;
      }

      /* 检测到唤醒词就置位：不要把置位条件和“回调是否注册”绑在一起，
         否则回调没注册时，即使识别成功 wake_flag 也永远为 false */
      if (wakenet_state == WAKENET_DETECTED)
      {
         if (!xiaozhi_websocket.wake_flag)
         {
            ESP_LOGI(TAG, "唤醒词命中");
            xiaozhi_websocket.wake_flag = true;
         }
         if (xiaozhi_websocket.wake_callback != NULL)
         {
            xiaozhi_websocket.wake_callback();
         }
      }
      // 唤醒词被唤醒，检测是否有人声，状态是否发生改变
      if (xiaozhi_websocket.wake_flag == true)
      {
         // 将新的状态改变
         xiaozhi_websocket.current_vad_state = vad_state;
         if (xiaozhi_websocket.current_vad_state != xiaozhi_websocket.last_vad_state)
         {
            if (xiaozhi_websocket.vad_channged_callback != NULL)
            {
               xiaozhi_websocket.vad_channged_callback();
            }
         }
         // 将状态保存
         xiaozhi_websocket.last_vad_state = xiaozhi_websocket.current_vad_state;
      }
      /* 唤醒词 + 人声同时满足，才把音频送进编码链路。
         上传开关由对话状态机控制：只有监听态才允许，
         说话态喇叭正在响，采集到的是自己的声音，上传会形成自问自答的回环。 */
      if (xiaozhi_websocket.mic_upload_enabled && vad_state == VAD_SPEECH)
      {
         // 判断是否有残留的数据，没发完
         if (result->vad_cache_size > 0)
         {
            int16_t *vad_create = result->vad_cache;
            // 将残留的数据写入到环形缓冲区
            xRingbufferSend(xiaozhi_websocket.ringbuf_handle, (const void *)vad_create, result->vad_cache_size, portMAX_DELAY);
         }
         // 将数据写入到环形缓冲区
         xRingbufferSend(xiaozhi_websocket.ringbuf_handle, processed_audio, result->data_size, portMAX_DELAY);
      }
   }
}
