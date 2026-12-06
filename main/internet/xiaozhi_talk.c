#include "internet/xiaozhi_talk.h"
#include "internet/xiaozhi_ws.h"
#include "common/common_types.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "talk";

/* 唤醒词去抖：同一句唤醒词可能连续多帧报 DETECTED */
#define WAKE_DEBOUNCE_MS 800
/* 监听态多久没检测到人声就回空闲（等下一次唤醒） */
#define IDLE_TIMEOUT_MS (20 * 1000)

static volatile talk_state_t s_state = TALK_IDLE;
static volatile bool s_activated = false;  /* 唤醒词是否已激活过会话 */
static volatile bool s_round_active = false; /* 已发 listen start 但还没发 stop */
static volatile int64_t s_last_speech_us = 0;
static TickType_t s_last_wake_tick = 0;
static void (*s_interrupt_cb)(void) = NULL;
static esp_timer_handle_t s_idle_timer = NULL;

extern xiaozhi_websocket_t xiaozhi_websocket;

static void talk_set_state(talk_state_t st)
{
    if (s_state != st)
    {
        ESP_LOGI(TAG, "对话状态: %d -> %d", (int)s_state, (int)st);
        s_state = st;

        /* 只有监听态才允许把麦克风数据传上去。
           说话态喇叭正在响，采集到的多半是自己的声音，继续上传会形成回环。 */
        xiaozhi_websocket.mic_upload_enabled = (st == TALK_LISTENING);
    }
}

/*===================== 协议消息 =====================*/
static bool send_listen_start(void)
{
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"session_id\":\"%s\",\"type\":\"listen\",\"state\":\"start\",\"mode\":\"auto\"}",
             xiaozhi_ws_get_session_id());
    return xiaozhi_ws_send_text_if_ready(buf);
}

static bool send_listen_stop(void)
{
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"session_id\":\"%s\",\"type\":\"listen\",\"state\":\"stop\"}",
             xiaozhi_ws_get_session_id());
    return xiaozhi_ws_send_text_if_ready(buf);
}

static bool send_abort(void)
{
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"session_id\":\"%s\",\"type\":\"abort\",\"reason\":\"wake_word_detected\"}",
             xiaozhi_ws_get_session_id());
    return xiaozhi_ws_send_text_if_ready(buf);
}

/*===================== 空闲检测 =====================*/
static void idle_check_cb(void *arg)
{
    (void)arg;

    if (s_state != TALK_LISTENING || s_round_active)
    {
        return; /* 不在监听、或正在说一轮话，都不算空闲 */
    }

    if (esp_timer_get_time() - s_last_speech_us > (int64_t)IDLE_TIMEOUT_MS * 1000)
    {
        ESP_LOGI(TAG, "已经 %d 秒没说话，回到空闲模式", IDLE_TIMEOUT_MS / 1000);
        talk_set_state(TALK_IDLE);
    }
}

/*===================== 音频上传任务 =====================*/
/* 从编码器输出队列取 opus 帧，只有监听态才真正发出去。
   非监听态也必须把数据取走（丢弃），否则队列满了会阻塞编码器。 */
static void upload_task(void *arg)
{
    (void)arg;

    while (1)
    {
        size_t n = 0;
        void *p = xRingbufferReceive(xiaozhi_websocket.encoder_out_ring_h,
                                     &n, portMAX_DELAY);
        if (p == NULL || n == 0)
        {
            continue;
        }

        if (s_state == TALK_LISTENING)
        {
            xiaozhi_ws_send_bin_if_ready(p, n);
        }

        vRingbufferReturnItem(xiaozhi_websocket.encoder_out_ring_h, p);
    }
}

/*===================== 事件处理 =====================*/
void xiaozhi_talk_on_ws_ready(void)
{
    s_activated = false;
    s_round_active = false;
    s_last_speech_us = esp_timer_get_time();

    /* 握手完成只代表链路可用，不代表"正在听"。
       先进空闲态：不上传麦克风、不响应 VAD，只有唤醒词能启动会话。
       这样环境噪音再大也不会把服务器叫醒。 */
    talk_set_state(TALK_IDLE);
}

void xiaozhi_talk_on_ws_lost(void)
{
    s_activated = false;
    s_round_active = false;
    talk_set_state(TALK_IDLE);
}

void xiaozhi_talk_on_tts_start(void)
{
    if (s_state == TALK_LISTENING)
    {
        talk_set_state(TALK_SPEAKING);
    }
}

void xiaozhi_talk_on_tts_stop(void)
{
    if (s_state == TALK_SPEAKING)
    {
        s_last_speech_us = esp_timer_get_time();
        talk_set_state(TALK_LISTENING);
    }
}

void xiaozhi_talk_on_speech_start(void)
{
    s_last_speech_us = esp_timer_get_time();

    if (s_state != TALK_LISTENING)
    {
        return; /* 说话态/空闲态都不发起新一轮 */
    }

    if (!s_round_active)
    {
        ESP_LOGI(TAG, "检测到人声，开始一轮对话");
        if (send_listen_start())
        {
            s_round_active = true;
        }
    }
}

void xiaozhi_talk_on_speech_end(void)
{
    s_last_speech_us = esp_timer_get_time();

    if (!s_round_active)
    {
        return;
    }

    ESP_LOGI(TAG, "人声结束，结束这一轮");
    send_listen_stop();
    s_round_active = false;
}

void xiaozhi_talk_on_wake_word(void)
{
    /* 去抖：一次唤醒可能连续多帧触发 */
    TickType_t now = xTaskGetTickCount();
    if (s_last_wake_tick != 0 && (now - s_last_wake_tick) < pdMS_TO_TICKS(WAKE_DEBOUNCE_MS))
    {
        return;
    }
    s_last_wake_tick = now;

    switch (s_state)
    {
    case TALK_SPEAKING:
        /* 正在播报时又喊唤醒词 -> 打断，服务器停止 TTS */
        ESP_LOGI(TAG, "说话中被打断（唤醒词），发送 abort");
        if (send_abort())
        {
            if (s_interrupt_cb != NULL)
            {
                s_interrupt_cb(); /* 清本地缓冲，立刻停声 */
            }
            s_round_active = false;
            s_last_speech_us = esp_timer_get_time();
            talk_set_state(TALK_LISTENING);
        }
        break;

    case TALK_LISTENING:
        s_last_speech_us = esp_timer_get_time();
        if (!s_activated)
        {
            ESP_LOGI(TAG, "唤醒词命中，启动会话（只需激活一次）");
            if (send_listen_start())
            {
                s_activated = true;
                s_round_active = true;
            }
        }
        else
        {
            ESP_LOGI(TAG, "唤醒词命中，开始新一轮");
            if (send_listen_start())
            {
                s_round_active = true;
            }
        }
        break;

    case TALK_IDLE:
        /* 空闲态被唤醒：重新进入监听并开启一轮 */
        if (xiaozhi_ws_is_ready())
        {
            ESP_LOGI(TAG, "空闲态被唤醒，重新进入监听");
            talk_set_state(TALK_LISTENING);
            s_last_speech_us = esp_timer_get_time();
            if (send_listen_start())
            {
                s_activated = true;
                s_round_active = true;
            }
        }
        else
        {
            ESP_LOGW(TAG, "链路未就绪，忽略唤醒");
        }
        break;

    default:
        break;
    }
}

/*===================== 对外接口 =====================*/
void xiaozhi_talk_set_interrupt_cb(void (*cb)(void))
{
    s_interrupt_cb = cb;
}

talk_state_t xiaozhi_talk_get_state(void)
{
    return s_state;
}

bool xiaozhi_talk_is_activated(void)
{
    return s_activated;
}

void xiaozhi_talk_init(void)
{
    s_activated = false;
    s_round_active = false;
    s_last_wake_tick = 0;
    s_last_speech_us = esp_timer_get_time();
    xiaozhi_websocket.mic_upload_enabled = false;
    talk_set_state(TALK_IDLE);

    /* 空闲检测：每 2 秒看一眼有没有太久没说话 */
    if (s_idle_timer == NULL)
    {
        esp_timer_create_args_t args = {
            .callback = idle_check_cb,
            .arg = NULL,
            .name = "talk_idle",
        };
        if (esp_timer_create(&args, &s_idle_timer) == ESP_OK)
        {
            esp_timer_start_periodic(s_idle_timer, 2 * 1000 * 1000);
        }
        else
        {
            ESP_LOGW(TAG, "空闲检测定时器创建失败");
        }
    }

    /* 音频上传任务 */
    xTaskCreate(upload_task, "talk_up", 4 * 1024, NULL, 4, NULL);

    ESP_LOGI(TAG, "对话状态机就绪（空闲 %d 秒后回待机）", IDLE_TIMEOUT_MS / 1000);
}
