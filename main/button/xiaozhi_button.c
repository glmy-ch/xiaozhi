#include "button/xiaozhi_button.h"
#define TAG "boordell_button"
button_handle_t sw2_handle;
button_handle_t sw3_handle;
void xiaozhi_button_init(void)
{
    // 创建sw2 AD按键 ADC大小为0~500
    button_config_t sw2_config = {0};
    button_adc_config_t sw2_but_adc_config = {
        .unit_id = ADC_UNIT_1,
        .adc_channel = 7,
        .button_index = 0,
        .min = 0,
        .max = 500};
    // 创建sw2按键句柄
    sw2_handle = NULL;
    // 创建sw2按键
    iot_button_new_adc_device(&sw2_config, &sw2_but_adc_config, &sw2_handle);
    if (sw2_handle == NULL)
    {
        ESP_LOGE(TAG, "sw2_handle create failed");
    }

    // sw3--------------------------------------------------------------------

    // 2.创建sw3按建 范围1.65
    button_config_t sw3_config = {0};
    button_adc_config_t sw3_but_adc_config = {
        .unit_id = ADC_UNIT_1,
        .adc_channel = 7,
        .button_index = 1,
        .min = 1300,
        .max = 1800};
    // 创建sw3按键句柄
    sw3_handle = NULL;
    iot_button_new_adc_device(&sw3_config, &sw3_but_adc_config, &sw3_handle);
    if (sw3_handle == NULL)
    {
        ESP_LOGE(TAG, "sw2_handle create failed");
    }
}
// 创建sw2的回调函数
void xiaozhi_button_front_register_cb(button_event_t sw2_event, button_cb_t cd, void *user_data)
{
    iot_button_register_cb(sw2_handle, sw2_event, NULL, cd, user_data);
}
void xiaozhi_button_back_register_cd(button_event_t sw3_event, button_cb_t cd, void *user_data)
{
    iot_button_register_cb(sw3_handle, sw3_event, NULL, cd, user_data);
}
