#pragma once
#include "freertos/FreeRTOS.h"
#include "esp_opus_enc.h"
#include "esp_log.h"
#include "freertos/ringbuf.h"
#include "common/common_types.h"
#include "string.h"
void xiaozhi_opus_encoder_init();
void xiaozhi_opus_encoder_task(void *arg);
