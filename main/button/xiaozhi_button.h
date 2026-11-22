#pragma once
#include "iot_button.h"
#include "button_adc.h"
#include "esp_log.h"
void xiaozhi_button_init(void);
void xiaozhi_button_front_register_cb(button_event_t sw2_event, button_cb_t cd, void *user_data);
void xiaozhi_button_back_register_cd(button_event_t sw3_event, button_cb_t cd, void *user_data);
