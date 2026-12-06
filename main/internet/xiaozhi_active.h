#pragma once
#include "esp_http_client.h"
#include "esp_event.h"
#include "esp_log.h"
#include <sys/param.h>
#include "esp_tls.h"
#include <stdio.h>
#include <stdint.h>
#include "esp_mac.h"    // esp_read_mac / ESP_MAC_WIFI_STA
#include "esp_random.h" // 供下面随机版使用
#include "esp_app_desc.h"
#include "common/common_types.h"
void xiaozhi_active_header(void);
void xiaozhi_active(void);
void uuid128_to_str(const uint8_t u[16], char out[37]);
void uuid128_from_mac(uint8_t out[16]);
void xiaozhi_active_request(void);
void xiaozhi_active_parse(char *res, int len);