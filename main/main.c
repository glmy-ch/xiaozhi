#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "button/xiaozhi_button.h"
#include "internet/xiaozhi_wifi.h"
#include "display/xiaozhi_lcd_tjpgd.h"
#include "display/xiaozhi_display.h"
#include "internet/xiaozhi_active.h"
#include "vodio/xiaozhi_sr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "vodio/xiaozhi_opus_decoder.h"
#include "vodio/xiaozhi_opus_encoder.h"
#include "internet/xiaozhi_ws.h"
#include "internet/xiaozhi_talk.h"

static const char *TAG = "app";
extern bool provisioned;
extern xiaozhi_websocket_t xiaozhi_websocket;

/* 打印内部 RAM 余量：FreeRTOS 内核对象 / Wi-Fi / 蓝牙只能用内部 RAM */
static void log_heap(const char *stage)
{
    ESP_LOGI(TAG, "[heap] %-12s free=%u internal=%u dma=%u",
             stage,
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));
}

/* WebSocket 状态通知：只做轻量提示，业务逻辑后续再接 */
static void ws_notify_handler(ws_notify_t event, int err_code, const char *text)
{
    switch (event)
    {
    case WS_NOTIFY_READY:
        ESP_LOGI(TAG, "WebSocket 握手完成，进入待机（等唤醒词）");
        xiaozhi_display_show_tip("待机中");
        xiaozhi_talk_on_ws_ready();
        break;
    case WS_NOTIFY_TIMEOUT:
        ESP_LOGW(TAG, "WebSocket 握手超时 err=%d", err_code);
        xiaozhi_display_show_tip("服务器无响应");
        xiaozhi_talk_on_ws_lost();
        break;
    case WS_NOTIFY_ERROR:
        ESP_LOGE(TAG, "WebSocket 错误 err=%d", err_code);
        xiaozhi_display_show_tip("连接失败");
        xiaozhi_talk_on_ws_lost();
        break;
    case WS_NOTIFY_DISCONNECTED:
        ESP_LOGW(TAG, "WebSocket 连接断开");
        xiaozhi_display_show_tip("连接已断开");
        xiaozhi_talk_on_ws_lost();
        break;
    case WS_NOTIFY_STT:
        /* 语音识别出的文本：显示在屏幕正中 */
        if (text != NULL)
        {
            xiaozhi_display_show_string(text, 0); /* time=0：不阻塞 */
        }
        break;
    case WS_NOTIFY_TTS_TEXT:
        /* TTS 字幕：与识别文本共用同一块显示区域 */
        if (text != NULL)
        {
            xiaozhi_display_show_string(text, 0);
        }
        break;
    case WS_NOTIFY_EMOTION:
        /* 表情：按名字匹配表情包 */
        if (text != NULL)
        {
            xiaozhi_display_show_emoji(text);
        }
        break;
    case WS_NOTIFY_TTS_START:
        ESP_LOGI(TAG, "服务器开始说话");
        xiaozhi_display_show_tip("正在说话");
        xiaozhi_talk_on_tts_start();
        break;
    case WS_NOTIFY_TTS_STOP:
        ESP_LOGI(TAG, "服务器说话结束，回到监听");
        xiaozhi_display_show_tip("监听中");
        xiaozhi_talk_on_tts_stop();
        break;
    default:
        break;
    }
}

/* 联网后：请求服务器 -> 判断激活状态 -> 显示激活码或进入正常流程 */
static void net_task(void *arg)
{
    (void)arg;

    if (!xiaozhi_wifi_wait_connected(portMAX_DELAY))
    {
        ESP_LOGW(TAG, "Wi-Fi 未连接，退出网络任务");
        vTaskDelete(NULL);
    }

    log_heap("before active");
    xiaozhi_active(); /* 内部发 HTTP 请求并解析，设置 active_flag / active_code */
    log_heap("after active");

    if (xiaozhi_websocket.active_flag)
    {
        ESP_LOGI(TAG, "设备已激活");
        xiaozhi_display_show_tip("设备已激活");
        /* 激活成功后 url / token 才就绪，此时才能建立 WebSocket */
        xiaozhi_ws_init();
    }
    else
    {
        const char *code = (xiaozhi_websocket.active_code != NULL)
                               ? xiaozhi_websocket.active_code
                               : "------";

        ESP_LOGE(TAG, "设备还没有被激活，请先激活设备，激活码=%s", code);

        char buf[128];
        snprintf(buf, sizeof(buf), "请到官方控制台激活设备\n激活码：%s", code);
        xiaozhi_display_show_string(buf, 0); /* time=0：不阻塞 */
        xiaozhi_display_show_tip("设备未激活");
    }
    vTaskDelete(NULL);
}

/* 按键回调函数 */
void button_cd(void *button_handle, void *user_data)
{
    (void)button_handle;
    uint8_t button_mode = (uint8_t)(intptr_t)user_data;
    if (button_mode == 1)
    {
        printf("背面按键被按下\n");
    }
    if (button_mode == 2)
    {
        printf("背面按键被长按\n");
        xiaozhi_wifi_reset();
    }
    if (button_mode == 3)
    {
        printf("前面按键被按下\n");
    }
}
/*======================创建一个用于测试的代码，将采集经过采集的数据压缩后直接解码播放==================*/
/* 本地回环测试：把编码器输出直接喂回解码器。
   现在音频改走服务器（xiaozhi_ws.c 的 ws_on_binary 会写入 decoder_in_ring_h），
   这条回环会和服务器音频抢同一个解码缓冲，所以先停用。 */
#if 0
void encoder_decoder_test_task(void *arg)
{
    // 从编码器的输出缓存区中读取数据，发送给解码器输入缓冲区
    while (1)
    {
        size_t data_size = 0;
        void *data = xRingbufferReceive(xiaozhi_websocket.encoder_out_ring_h, &data_size, portMAX_DELAY);
        if (data != NULL)
        {
            xRingbufferSend(xiaozhi_websocket.decoder_in_ring_h, data, data_size, portMAX_DELAY);
        }
        // 回收缓冲区
        vRingbufferReturnItem(xiaozhi_websocket.encoder_out_ring_h, data);
    }
}
#endif
void app_main(void)
{
    /* 初始化 LVGL 显示 */
    xiaozhi_lvgl_init();
    log_heap("boot");
    /* 按键初始化 */
    xiaozhi_button_init();
    /* 初始化 wifi（未配网时会在屏幕上画出配网二维码，二维码由 wifi 事件回调负责清除） */
    xiaozhi_wifi_init();
    log_heap("after wifi");

    /* 注册按键回调 */
    xiaozhi_button_back_register_cd(BUTTON_SINGLE_CLICK, button_cd, (void *)1);
    xiaozhi_button_back_register_cd(BUTTON_LONG_PRESS_START, button_cd, (void *)2);
    xiaozhi_button_front_register_cb(BUTTON_SINGLE_CLICK, button_cd, (void *)3);
    // 创建所有的环形缓冲区
    xiaozhi_sr_create_ringbuffer();
    /*人声检测初始化*/
    xiaozhi_sr_init();
    // 初始化语音解码
    xiaozhi_opus_encoder_init();
    // 初始化音频压缩
    xiaozhi_opus_decoder_init();
    // 本地回环测试已停用：音频改由服务器下发（见 xiaozhi_ws.c 的 ws_on_binary）
    // xTaskCreate(encoder_decoder_test_task, "encoder_decoder_test_task", 4096, NULL, 5, NULL);
    if (!provisioned)
    {
        ESP_LOGI(TAG, "还没有配过网，等待手机配网");
        xiaozhi_display_show_tip("还没配过网哦，请先配置");
    }

    /* 对话状态机：链路就绪后自动进入监听模式 */
    xiaozhi_talk_init();
    /* 唤醒词命中时驱动状态机（xiaozhi_sr 检测到唤醒词后会调用这个回调） */
    xiaozhi_websocket.wake_callback = xiaozhi_talk_on_wake_word;
    /* 打断时清空未播完的音频，避免 abort 之后还继续响半秒 */
    xiaozhi_talk_set_interrupt_cb(xiaozhi_opus_decoder_flush);

    /* WebSocket 的状态通知先注册；连接本身等激活成功后由 net_task 发起 */
    xiaozhi_ws_set_notify_cb(ws_notify_handler);

    /* 等拿到 IP 后再发请求；栈给大一点，TLS 握手吃栈 */
    xTaskCreate(net_task, "net", 6144, NULL, 5, NULL);
}
