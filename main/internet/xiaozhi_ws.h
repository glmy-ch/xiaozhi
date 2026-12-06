#pragma once
#include <stdbool.h>
#include <stddef.h>

/*============== WebSocket 连接状态机 ==============*/
typedef enum
{
    WS_STATE_IDLE = 0,   /* 未连接 */
    WS_STATE_CONNECTING, /* 已 start，等 TCP/TLS 建立 */
    WS_STATE_HELLO_SENT, /* 连接已建立、hello 已发出，等服务器回应 */
    WS_STATE_READY,      /* 已收到服务器 hello，可以发 listen / 音频 */
    WS_STATE_FAILED,     /* 超时或握手失败 */
} ws_state_t;

/*============== 需要通知上层的事件 ==============*/
typedef enum
{
    WS_NOTIFY_READY = 0,    /* 握手完成，可以进入对话 */
    WS_NOTIFY_TIMEOUT,      /* 等待服务器 hello 超时 */
    WS_NOTIFY_ERROR,        /* 握手 / 传输错误 */
    WS_NOTIFY_DISCONNECTED, /* 连接意外断开 */
    WS_NOTIFY_STT,          /* 语音识别文本（text 参数有效） */
    WS_NOTIFY_TTS_TEXT,     /* TTS 字幕文本（text 参数有效） */
    WS_NOTIFY_EMOTION,      /* 表情名称（text 参数有效） */
    WS_NOTIFY_TTS_START,    /* 服务器开始下发 TTS 语音 */
    WS_NOTIFY_TTS_STOP,     /* 服务器 TTS 语音结束 */
} ws_notify_t;

/* 通知回调：在 WebSocket 事件任务或 esp_timer 任务中被调用。
   实现里只做轻量动作（显示提示、置标志），不要长耗时阻塞。
   注意：text 指针只在回调内有效，回调返回后底层 cJSON 会被释放，
        如需长期保存必须自己 strdup。 */
typedef void (*ws_notify_cb_t)(ws_notify_t event, int err_code, const char *text);

/* 建立 WebSocket 连接并发起 hello 握手 */
void xiaozhi_ws_init(void);

/* 注册事件通知回调（在 xiaozhi_ws_init 之前调用） */
void xiaozhi_ws_set_notify_cb(ws_notify_cb_t cb);

/* 是否已完成握手——只有为 true 才允许发送业务消息 */
bool xiaozhi_ws_is_ready(void);

/* 发送文本消息（JSON）。仅在握手完成（READY）时真正发出，
   否则记一条警告并返回 false——防止在 hello 之前把协议搞乱。 */
bool xiaozhi_ws_send_text_if_ready(const char *json);

/* 发送二进制帧（opus 音频）。同样只在 READY 时真正发出。 */
bool xiaozhi_ws_send_bin_if_ready(const void *data, size_t len);

/* 查询当前状态（调试用） */
ws_state_t xiaozhi_ws_get_state(void);

/* 服务器 hello 里返回的会话 ID；未握手时返回空字符串 */
const char *xiaozhi_ws_get_session_id(void);
