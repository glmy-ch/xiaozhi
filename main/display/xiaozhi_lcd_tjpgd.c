#include "display/xiaozhi_lcd_tjpgd.h"
#include "freertos/semphr.h"
/*===================================定义基础参数=====================================*/
#define TAG "boorbell_lcd"
#define EXAMPLE_LCD_PIXEL_CLOCK_HZ (20 * 1000 * 1000)
#define EXAMPLE_LCD_BK_LIGHT_ON_LEVEL 1
#define EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL !EXAMPLE_LCD_BK_LIGHT_ON_LEVEL
#define EXAMPLE_PIN_NUM_DATA0 48 /*!< for 1-line SPI, this also refereed as MOSI */
#define EXAMPLE_PIN_NUM_PCLK 47
#define EXAMPLE_PIN_NUM_CS 21
#define EXAMPLE_PIN_NUM_DC 45
#define EXAMPLE_PIN_NUM_RST 16
#define EXAMPLE_PIN_NUM_BK_LIGHT 40
/*===================================定义屏幕大小=======================================*/
#define EXAMPLE_LCD_H_RES 320
#define EXAMPLE_LCD_V_RES 240
#define IMAGE_W 320
#define IMAGE_H 240
/*====================================定义命令参数======================================*/
#define EXAMPLE_LCD_CMD_BITS 8
#define EXAMPLE_LCD_PARAM_BITS 8

#define PARALLEL_LINES 16
/*===================================定义图片参数======================================*/
extern const uint8_t image_jpg_start[] asm("_binary_image_jpg_start");
extern const uint8_t image_jpg_end[] asm("_binary_image_jpg_end");
/*===================================缓冲区与句柄=======================================*/
#define LCD_HOST SPI2_HOST
/* 整帧 RGB565 像素缓冲：只分配一次，反复复用，避免每帧泄漏 153KB */
static uint16_t *pixels = NULL;
/* 两条 DMA 行缓冲，配合 on_color_trans_done 做乒乓 */
static uint16_t *s_lines[2];

/* 面板对象句柄：所有 esp_lcd_panel_xxx() 的第一个参数，在这里"定义"（赋值在 init 里） */
esp_lcd_panel_handle_t panel_handle = NULL;
/* SPI IO 句柄：LVGL 注册刷屏完成回调时要用，所以也要暴露出去 */
esp_lcd_panel_io_handle_t io_handle = NULL;

/* SPI 传输完成信号量：draw_bitmap 是异步的，不等它就会拿被覆写的缓冲去发 */
static SemaphoreHandle_t s_trans_done_sem = NULL;

/*===================================SPI 传输完成回调===================================*/
static bool lcd_color_trans_done_cb(esp_lcd_panel_io_handle_t panel_io,
                                    esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    BaseType_t woken = pdFALSE;
    if (s_trans_done_sem)
    {
        xSemaphoreGiveFromISR(s_trans_done_sem, &woken);
    }
    return woken == pdTRUE;
}
/*===================================整屏填充=========================================*/
/* 用纯色填满整屏：每次发 PARALLEL_LINES 行，靠 on_color_trans_done 回调给的信号量等传输完成，
 * 避免 DMA 还在读缓冲时就被下一块覆盖。
 * 只能在 LVGL 接管 IO 回调之前调用（init 内部就是这么用的）。 */
void boorbell_lcd_fill(uint16_t color)
{
    const size_t count = (size_t)EXAMPLE_LCD_H_RES * PARALLEL_LINES;
    if (pixels == NULL)
    {
        pixels = heap_caps_malloc(count * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        configASSERT(pixels);
    }
    for (size_t i = 0; i < count; i++)
    {
        pixels[i] = color;
    }
    for (int y = 0; y < EXAMPLE_LCD_V_RES; y += PARALLEL_LINES)
    {
        int h = EXAMPLE_LCD_V_RES - y;
        if (h > PARALLEL_LINES)
        {
            h = PARALLEL_LINES;
        }
        (void)xSemaphoreTake(s_trans_done_sem, 0); /* 清掉可能残留的信号 */
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel_handle, 0, y, EXAMPLE_LCD_H_RES, y + h, pixels));
        xSemaphoreTake(s_trans_done_sem, portMAX_DELAY);
    }
}

// 初始化LCD
void boorbell_lcd_tjpgd_init(void)
{
    // 定义初始化引脚
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << EXAMPLE_PIN_NUM_BK_LIGHT};
    // Initialize the GPIO of backlight
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));

    // 信号量必须在创建 panel io 之前准备好，否则第一帧回调靠空指针崩
    if (s_trans_done_sem == NULL)
    {
        s_trans_done_sem = xSemaphoreCreateBinary();
        configASSERT(s_trans_done_sem);
    }
    // 创建SPI总线
    spi_bus_config_t buscfg = {
        .sclk_io_num = EXAMPLE_PIN_NUM_PCLK,
        .mosi_io_num = EXAMPLE_PIN_NUM_DATA0,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = PARALLEL_LINES * EXAMPLE_LCD_H_RES * 2 + 8};
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));
    // 创建SPI IO（io_handle 是全局变量，定义在上面，LVGL 后面还要用它注册回调）
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = EXAMPLE_PIN_NUM_DC,
        .cs_gpio_num = EXAMPLE_PIN_NUM_CS,
        .pclk_hz = EXAMPLE_LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = EXAMPLE_LCD_CMD_BITS,
        .lcd_param_bits = EXAMPLE_LCD_PARAM_BITS,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = lcd_color_trans_done_cb,
    };
    // 初始化SPI
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io_handle));
    // 定义面板
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = EXAMPLE_PIN_NUM_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    // 创建ST7789芯片驱动函数
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &panel_handle));

    // the LCD panel driver. (Different LCD screens may need different levels)
    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL));

    // Reset the display
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));

    // Initialize LCD panel
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));

    // 320x240 横屏：芯片 GRam 原生是 240x320，不翻 XY 就会斜着撕
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_handle, true));
    esp_lcd_panel_mirror(panel_handle, true, false);
    // ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_handle, true));

    // Turn on the screen
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));
    // 先清一屏黑，把上电残留的雪花噪点盖掉，再亮背光
    boorbell_lcd_fill(0x0000);
    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, EXAMPLE_LCD_BK_LIGHT_ON_LEVEL));
}
