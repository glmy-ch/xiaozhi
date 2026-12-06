#pragma once
#include <stdbool.h>

/*============== 对话状态机 ==============
   注意：这和 xiaozhi_ws.h 里的 ws_state_t 是两个层次。
   ws_state_t   管链路（TCP/TLS/握手）能到哪一步；
   talk_state_t 管对话（该不该发消息、能不能被打断、要不要上传麦克风）。
========================================*/
typedef enum
{
    TALK_IDLE = 0,  /* 空闲：链路可能就绪，但不发消息、不上传麦克风，等唤醒 */
    TALK_LISTENING, /* 监听：上传麦克风给服务器，喇叭保持静音 */
    TALK_SPEAKING,  /* 说话：服务器正在发声，停止上传，避免声音回传 */
} talk_state_t;

/* 初始化：清状态、建上传任务、启动空闲检测 */
void xiaozhi_talk_init(void);

/*------ 链路事件：由 WebSocket 通知转进来 ------*/
void xiaozhi_talk_on_ws_ready(void); /* 握手完成 → 进入监听 */
void xiaozhi_talk_on_ws_lost(void);  /* 断开/超时/出错 → 回到空闲 */

/*------ 服务器语音生命周期：由 WebSocket 通知转进来 ------*/
void xiaozhi_talk_on_tts_start(void); /* 服务器开始说话 → SPEAKING */
void xiaozhi_talk_on_tts_stop(void);  /* 服务器说完 → LISTENING */

/*------ VAD 事件：由 xiaozhi_sr 在状态发生变化时调用 ------*/
void xiaozhi_talk_on_speech_start(void); /* 检测到人声开始 */
void xiaozhi_talk_on_speech_end(void);   /* 人声结束 */

/*------ 唤醒词命中：注册为 xiaozhi_websocket.wake_callback ------*/
void xiaozhi_talk_on_wake_word(void);

/* 打断回调：abort 消息发出后调用，用来清空音频缓冲。
   不注册也行，只是打断会"延迟半秒才停"。 */
void xiaozhi_talk_set_interrupt_cb(void (*cb)(void));

/* 供上层查询/显示 */
talk_state_t xiaozhi_talk_get_state(void);
bool xiaozhi_talk_is_activated(void);
