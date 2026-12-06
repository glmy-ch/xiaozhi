#pragma once
#include "stdbool.h"
#include "esp_vad.h"
#include "freertos/ringbuf.h"
typedef struct
{
    char *websoket_url;   // 服务器的地址
    char *websoket_token; // 访问令牌
    bool active_flag;     // 激活状态
    char *active_code;    // 激活码
    char *Device_id;      // 设备id
    char *Client_id;      // 客户端id

    bool wake_flag;                // 唤醒状态
    vad_state_t last_vad_state;    // 上一次的vad状态
    vad_state_t current_vad_state; //    当前的vad状态

    void (*wake_callback)(void);         // 唤醒回调函数
    void (*vad_channged_callback)(void); // vad状态改变回调函数
    // 所有环形缓冲区句柄
    RingbufHandle_t ringbuf_handle;
    RingbufHandle_t encoder_out_ring_h;
    RingbufHandle_t decoder_in_ring_h;

    /* 仅监听态允许把麦克风数据上传给服务器。
       说话态喇叭正在响，此时采集到的多半是自己的声音；
       若继续上传会形成"自己听自己"的回环，所以由对话状态机控制此开关。 */
    volatile bool mic_upload_enabled;
} xiaozhi_websocket_t;
extern xiaozhi_websocket_t xiaozhi_websocket;
// 定义一个用于存放表情包索引的结构体
typedef struct
{
    char *name;  // 表情包名称
    char *eomji; // 表情包内容
} eomji_t;
