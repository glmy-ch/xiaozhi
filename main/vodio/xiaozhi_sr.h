#pragma once
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "vodio/xiaozhi_hard_codec.h"
#include "esp_log.h"

void xiaozhi_sr_init(void);
void xiaozhi_sr_feed_task(void *arg);
void xiaozhi_sr_fetch_task(void *arg);
void xiaozhi_sr_create_ringbuffer(void);