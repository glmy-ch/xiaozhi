#pragma once

#include "esp_err.h"

/* 初始化 LCD（SPI + ST7789）和 LVGL，并把面板注册给 LVGL */
esp_err_t xiaozhi_lvgl_init(void);

/* 显示 LVGL 官方 music demo */
void xiaozhi_display_demo_Show(void);
