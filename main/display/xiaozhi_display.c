#include "display/xiaozhi_display.h"
#include "esp_lvgl_port.h"
#include "display/xiaozhi_lcd_tjpgd.h"
#include "esp_log.h"
#include "lv_demos.h"

#define TAG "xiaozhi_display"

/* 屏幕分辨率（与 xiaozhi_lcd_tjpgd.c 保持一致） */
#define LCD_H_RES 320
#define LCD_V_RES 240
/* LVGL 绘制缓冲区高度：320 * 10 像素，双缓冲共约 12.8KB 内部 RAM */
#define LCD_DRAW_BUFF_HEIGHT 10

static lv_display_t *lvgl_disp = NULL;

esp_err_t xiaozhi_lvgl_init(void)
{
    /* 1. 先把 LCD 驱动（SPI + ST7789）初始化好，panel_handle / io_handle 变为有效 */
    boorbell_lcd_tjpgd_init();

    /* 2. 初始化 LVGL 移植层（建 LVGL 任务、tick 定时器等） */
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,       /* LVGL task priority */
        .task_stack = 6144,       /* LVGL task stack size */
        .task_affinity = -1,      /* LVGL task pinned to core (-1 is no affinity) */
        .task_max_sleep_ms = 500, /* Maximum sleep in LVGL task */
        .timer_period_ms = 5      /* LVGL timer tick period in ms */
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "LVGL port initialization failed");

    /* 3. 把这块面板注册给 LVGL
     *    注意：SPI 屏用 lvgl_port_add_disp()；
     *    lvgl_port_add_disp_rgb() 是给 RGB 接口屏（esp_lcd_rgb_panel）专用的，用错会在开机时断言失败 */
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io_handle,
        .panel_handle = panel_handle,
        .buffer_size = LCD_H_RES * LCD_DRAW_BUFF_HEIGHT, /* 单位：像素 */
        .double_buffer = true,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma = true, /* 缓冲区放到 DMA 可访问的内存，刷屏更快 */
            .buff_spiram = false,
            .swap_bytes = true, /* ST7789 走 SPI，RGB565 要交换高低字节，否则颜色错乱 */
            .full_refresh = false,
            .direct_mode = false, /* 这两个都要求整屏缓冲，我们用局部缓冲，必须为 false */
        }};
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(lvgl_disp != NULL, ESP_FAIL, TAG, "Failed to add LVGL display");

    ESP_LOGI(TAG, "LCD + LVGL init done (%dx%d)", LCD_H_RES, LCD_V_RES);
}

/* 显示 LVGL 官方 music demo */
void xiaozhi_display_demo_Show(void)
{
    /* Show LVGL objects */
    lvgl_port_lock(0);
    // 使用LVGL创建一个背景
    lv_obj_t *bg = lv_obj_create(lv_scr_act());
    // 设置背景颜色
    lv_obj_set_style_bg_color(bg, lv_color_hex(0x003a57), 0);
    // 创建一个标签
    lv_obj_t *label_text = lv_label_create(bg);
    // 设置标签的颜色为白色
    lv_obj_set_style_text_color(label_text, lv_color_hex(0xffffff), 0);
    // 设置标签的文本
    lv_label_set_text(label_text, "hello world");
    // 设置标签的位置 将标签放到居中
    lv_obj_set_align(label_text, LV_ALIGN_CENTER);
    lvgl_port_unlock();
}
