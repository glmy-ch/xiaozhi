#include <stdio.h>
#include "button/xiaozhi_button.h"
#include "internet/xiaozhi_wifi.h"
#include "display/xiaozhi_lcd_tjpgd.h"
#include "display/xiaozhi_display.h"
// 按键回调函数
void button_cd(void *button_handle, void *user_data)
{
    uint8_t button_mode = (uint8_t)(intptr_t)user_data;
    if (button_mode == 1)
    {
        printf("背面按键被按下\n");
    }
    if (button_mode == 2)
    {
        printf("背面按键被长按\n");
    }
    if (button_mode == 3)
    {
        printf("前面按键被按下\n");
    }
}

void app_main(void)
{
    // // 按键初始化
    // xiaozhi_button_init();
    // // wifi初始化
    // xiaozhi_wifi_init();
    // // 按键注册回调函数
    // 初始化LVGL显示
    xiaozhi_lvgl_init();
    // 显示demo
    xiaozhi_display_demo_Show();
}
