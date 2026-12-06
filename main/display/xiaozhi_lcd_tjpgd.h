#pragma once
#include <stdio.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_check.h"
#include <string.h>
#include "display/xiaozhi_display.h"

/* 初始化 SPI + ST7789 面板，并点亮背光 */
void boorbell_lcd_tjpgd_init(void);

/* 用纯色填充整屏（0x0000 = 黑）。
 * 注意：LVGL 接管 IO 的 on_color_trans_done 回调之后就不要再调它了，否则等不到传输完成信号。 */
void boorbell_lcd_fill(uint16_t color);

/* 下面两个句柄在 boorbell_lcd_tjpgd_init() 里创建，供 xiaozhi_display.c 的 LVGL 使用。
 * 定义（赋值）在 xiaozhi_lcd_tjpgd.c 里，这里只能写 extern 声明，不能带初始化。 */
extern esp_lcd_panel_handle_t panel_handle; /* ST7789 面板对象句柄：reset/init/draw_bitmap 都用它 */
extern esp_lcd_panel_io_handle_t io_handle; /* SPI IO 句柄：LVGL 注册刷屏完成回调时要用 */
