#pragma once

#include "esp_err.h"
#include "stdint.h"

/* 初始化 LCD（SPI + ST7789）和 LVGL，并把面板注册给 LVGL */
esp_err_t xiaozhi_lvgl_init(void);

/* 显示配网二维码（内部会加 LVGL 锁） */
void xiaozhi_display_wifi_qrcode(const char *data, uint32_t data_len);
/* 清除配网二维码 */
void xiaozhi_display_wifi_qrcode_clear(void);

// 设定需要显示的数据
void xiaozhi_display_show_string(const char *text, uint32_t time);
void xiaozhi_display_show_emoji(const char *text);
void xiaozhi_display_show_tip(const char *text);

/* ---------- 以下为新增的可选接口，旧的调用方式完全不受影响 ---------- */

/* 界面状态：决定光环颜色、涟漪速度、声波是否跳动、副文案默认值 */
typedef enum
{
    XIAOZHI_UI_IDLE = 0, /* 待机：陶土橙 */
    XIAOZHI_UI_LISTEN,   /* 聆听：浓橙，涟漪加快，声波跳动 */
    XIAOZHI_UI_TALK,     /* 回答：琥珀金，声波跳动 */
    XIAOZHI_UI_SETUP,    /* 配网：隐藏光环与声波，文案块下移 */
} xiaozhi_ui_state_t;

/* 显式切换界面状态。
 * 不调用也能工作：show_tip 会按文本关键词自动推断。
 * 一旦调用过一次，状态即被锁定，不再自动推断。 */
void xiaozhi_display_set_state(xiaozhi_ui_state_t state);

/* 显式设置副文案（主文案下方那行小字）。
 * 传 NULL 表示交还给状态默认文案。 */
void xiaozhi_display_show_sub(const char *text);