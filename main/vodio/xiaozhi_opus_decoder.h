#pragma once
#include "esp_opus_dec.h"
#include "freertos/ringbuf.h"
#include "freertos/FreeRTOS.h"

/* 初始化解码器 + 解码任务 + 播放任务（两者分开，避免播放阻塞解码） */
void xiaozhi_opus_decoder_init(void);

/* 打断时调用：丢弃尚未解码的 opus 包与尚未播放的 PCM，
   否则 abort 之后喇叭还会把缓存里的音频播完，听起来像"延迟半秒才停" */
void xiaozhi_opus_decoder_flush(void);
