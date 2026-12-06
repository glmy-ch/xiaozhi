#include "xiaozhi_hard_codec.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
static const char *TAG = "codec";
i2c_master_bus_handle_t i2c_bus_handle_0;
i2s_chan_handle_t i2s_tx_chan_handle;
i2s_chan_handle_t i2s_rx_chan_handle;
esp_codec_dev_handle_t codec_dev_handle;
extern const uint8_t menling_start[] asm("_binary_menling_pcm_start");
extern const uint8_t menling_end[] asm("_binary_menling_pcm_end");

void xiaozhi_hard_codec_i2c_init(void)
{
    i2c_master_bus_config_t i2c_bus_config = {0};
    i2c_bus_config.i2c_port = I2C_NUM_0;
    i2c_bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
    i2c_bus_config.scl_io_num = GPIO_NUM_1;
    i2c_bus_config.sda_io_num = GPIO_NUM_0;
    i2c_bus_config.glitch_ignore_cnt = 7;
    i2c_bus_config.flags.enable_internal_pullup = true;
    i2c_new_master_bus(&i2c_bus_config, &i2c_bus_handle_0);
}

void xiaozhi_hard_codec_i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear_after_cb = true; // 没数据就发 0，别再循环最后 15ms
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(16, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = GPIO_NUM_3,
            .bclk = GPIO_NUM_2,
            .ws = GPIO_NUM_5,
            .dout = GPIO_NUM_6,
            .din = GPIO_NUM_4},
    };
    // 创建通道
    i2s_new_channel(&chan_cfg, &i2s_tx_chan_handle, &i2s_rx_chan_handle);
    // 初始化通道
    i2s_channel_init_std_mode(i2s_tx_chan_handle, &std_cfg);
    i2s_channel_init_std_mode(i2s_rx_chan_handle, &std_cfg);
    // 使能通道
    i2s_channel_enable(i2s_tx_chan_handle);
    i2s_channel_enable(i2s_rx_chan_handle);
}

// 音频播放初始化
void xiaozhi_hard_codec_init(void)
{
    xiaozhi_hard_codec_i2c_init();
    xiaozhi_hard_codec_i2s_init();
    // 为编解码器设备实现控制接口，数据接口和 GPIO 接口 (使用默认提供的接口实现)
    audio_codec_i2s_cfg_t i2s_cfg = {
        .rx_handle = i2s_rx_chan_handle,
        .tx_handle = i2s_tx_chan_handle,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    audio_codec_i2c_cfg_t i2c_cfg = {.addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = i2c_bus_handle_0};
    const audio_codec_ctrl_if_t *out_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    // 基于控制接口和 ES8311 特有的配置实现 audio_codec_if_t 接口
    es8311_codec_cfg_t es8311_cfg = {
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .ctrl_if = out_ctrl_if,
        .gpio_if = gpio_if,
        .pa_pin = GPIO_NUM_7,
        .use_mclk = true,
    };
    const audio_codec_if_t *out_codec_if = es8311_codec_new(&es8311_cfg);
    if (out_codec_if == NULL)
    {
        ESP_LOGE(TAG, "es8311_codec_new failed，先检查 I2C 是否通（GPIO0/GPIO1）、ES8311 地址");
        return;
    }
    // 通过 API esp_codec_dev_new 获取 esp_codec_dev_handle_t 句柄 参考下面代码用获取到的句柄来进行播放和录制操作:
    esp_codec_dev_cfg_t dev_cfg = {
        .codec_if = out_codec_if,              // es8311_codec_new 获取到的接口实现
        .data_if = data_if,                    // audio_codec_new_i2s_data 获取到的数据接口实现
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT, // 设备同时支持录制和播放
    };
    codec_dev_handle = esp_codec_dev_new(&dev_cfg);
    if (codec_dev_handle == NULL)
    {
        ESP_LOGE(TAG, "esp_codec_dev_new failed, codec 句柄为空，后面所有播放都不会有声音");
        return;
    }
    // 以下代码展示如何播放音频
    esp_err_t ret = esp_codec_dev_set_out_vol(codec_dev_handle, 60.0);
    ESP_LOGI(TAG, "set_out_vol ret=%d", ret);
    ret = esp_codec_dev_set_in_gain(codec_dev_handle, 15.0);
    ESP_LOGI(TAG, "set_in_gain ret=%d", ret);
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = 16000,
        .channel = 2, // 必须和 I2S 的 I2S_SLOT_MODE_STEREO 一致，单声道数据由 xiaozhi_hard_codec_play 补齐
        .bits_per_sample = 16,
    };
    ret = esp_codec_dev_open(codec_dev_handle, &fs);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_codec_dev_open failed: %d", ret);
    }
    else
    {
        ESP_LOGI(TAG, "codec opened: %u Hz, %u ch, %u bit",
                 (unsigned)fs.sample_rate, (unsigned)fs.channel, (unsigned)fs.bits_per_sample);
    }
}

// I2S 和 ES8311 是按 16bit 立体声打开的（channel = 2），
// 但所有音频源（menling.pcm、浏览器麦克风）都是 16kHz 单声道。
// 必须把每个采样复制成 L/R 两份再写，否则硬件会把相邻两个采样当成一对左右声道，
// 结果就是播放速度翻倍、音调升高、每帧只消费一半时间导致 DMA 长期饥饿。
#define CODEC_CHUNK_SAMPLES 1024 // 单次转换的采样数，缓冲 1024 * 2 * 2 = 4KB
WORD_ALIGNED_ATTR static int16_t s_stereo_buf[CODEC_CHUNK_SAMPLES * 2];

esp_err_t xiaozhi_hard_codec_play(const uint8_t *data, uint32_t data_len)
{
    if (data == NULL || data_len < 2)
    {
        return ESP_ERR_INVALID_ARG;
    }

    const int16_t *in = (const int16_t *)data;
    uint32_t total = data_len / 2; // 单声道采样总数
    uint32_t done = 0;
    esp_err_t ret = ESP_OK;

    // 分块转换，避免为大文件（如 44KB 的提示音）一次性申请大缓冲
    while (done < total)
    {
        uint32_t n = total - done;
        if (n > CODEC_CHUNK_SAMPLES)
        {
            n = CODEC_CHUNK_SAMPLES;
        }
        for (uint32_t i = 0; i < n; i++)
        {
            s_stereo_buf[2 * i] = in[done + i];
            s_stereo_buf[2 * i + 1] = in[done + i];
        }
        // n 个采样 -> n 帧 -> n * 4 字节
        ret = esp_codec_dev_write(codec_dev_handle, s_stereo_buf, n * 4);
        if (ret != ESP_OK)
        {
            // 写失败必须暴露出来，否则上层只会看到“函数返回了”而听不到声音
            ESP_LOGE(TAG, "esp_codec_dev_write failed: %d (len=%u)", ret, (unsigned)(n * 4));
            break;
        }
        done += n;
    }
    return ret;
}
//
#define REC_CHUNK_SAMPLES 512 // 单次读取的采样数（立体声，缓冲 512 * 2 * 2 = 2KB）
WORD_ALIGNED_ATTR static int16_t s_rec_stereo[REC_CHUNK_SAMPLES * 2];

esp_err_t xiaozhi_hard_codec_record(uint8_t *data, uint32_t data_len)
{
    if (codec_dev_handle == NULL || data == NULL || data_len == 0)
    {
        // 句柄没建起来时必须报错，调用方靠这个返回值决定要不要让出 CPU，
        // 否则上层会变成纯空转，把 IDLE 饿死触发任务看门狗。
        return ESP_ERR_INVALID_STATE;
    }

    // I2S/codec 是立体声读的，但 AFE 用单声道（input_format = "M"），
    // 这里读立体声后把 L/R 平均成单声道，否则数据错位、唤醒永远不触发。
    int16_t *out = (int16_t *)data;
    uint32_t total = data_len / 2; // 目标采样数（单声道）
    uint32_t done = 0;
    while (done < total)
    {
        uint32_t n = total - done;
        if (n > REC_CHUNK_SAMPLES)
        {
            n = REC_CHUNK_SAMPLES;
        }
        esp_err_t ret = esp_codec_dev_read(codec_dev_handle, s_rec_stereo, n * 4);
        if (ret != ESP_OK)
        {
            ESP_LOGE(TAG, "esp_codec_dev_read failed: %d (len=%u)", ret, (unsigned)(n * 4));
            return ret;
        }
        for (uint32_t i = 0; i < n; i++)
        {
            out[done + i] = (int16_t)(((int32_t)s_rec_stereo[2 * i] + s_rec_stereo[2 * i + 1]) / 2);
        }
        done += n;
    }
    return ESP_OK;
}
void xiaozhi_hard_codec_play_menling(void)
{
    xiaozhi_hard_codec_play(menling_start, menling_end - menling_start);
}
