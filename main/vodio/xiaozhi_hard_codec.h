#pragma once
#include <stdint.h>
#include "esp_err.h"
/*============================== 对外接口 ==================================*/
/* 初始化 ES8311 放音链路（I2C 控制 + I2S 数据 + codec 设备）；硬件参数在 .c 内写死 */
void xiaozhi_hard_codec_init(void);

/* 播放一段 16k/16bit 单声道 PCM（内部自动复制成 L/R 立体声），阻塞到写完 */
esp_err_t xiaozhi_hard_codec_play(const uint8_t *data, uint32_t len);

/* 录制一段 PCM；codec 句柄未初始化时返回 ESP_ERR_INVALID_STATE */
esp_err_t xiaozhi_hard_codec_record(uint8_t *data, uint32_t len);

/* 播放内置提示音（menling.pcm） */
void xiaozhi_hard_codec_play_menling(void);