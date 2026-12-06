# 小智语音助手（ESP32-S3）

一块「能说话」的桌面小屏：**本地唤醒词**（你好小智）→ **云端对话** → **语音回复 + 表情 + 字幕**。

基于 ESP32-S3（8 MB Flash + 8 MB PSRAM）、320×240 ST7789 SPI 屏、ES8311 音频 Codec，运行 ESP-IDF v5.3.1 + LVGL 9.6 + esp-sr AFE。

> 屏幕 UI 预览：[docs/ui-final-preview.html](docs/ui-final-preview.html)（浏览器直接打开）

---

## 功能特性

| 模块 | 说明 |
| --- | --- |
| 显示 | 320×240 ST7789，LVGL 9 渐变背景 / 状态胶囊 / 圆头像 / 提示行；界面中文用 `78/xiaozhi-fonts` 的 `font_puhui_14_1` 全字库（6650 字形），另附 16 px 子集生成脚本（可选） |
| 配网 | BLE 配网 + 屏幕二维码（`{"ver","name","pop","transport"}`），手机扫码即可联网 |
| 激活 | 联网后请求 OTA 接口，未激活时屏幕显示激活码，到官方控制台激活后自动进入对话 |
| 唤醒 | 本地离线唤醒（esp-sr AFE + `wn9s_nihaoxiaozhi`），不联网也能跑 |
| 对话 | WebSocket 长连接：hello 握手 → 上传 Opus 音频 → 接收 TTS 音频 → 解码播放；支持 AEC/VAD、语音打断（abort） |
| 音频 | ES8311 + I2S（16 kHz / 16 bit），Opus 编解码，环形缓冲解耦采集与网络 |
| 状态机 | `TALK_IDLE / LISTENING / SPEAKING` 三层状态，链路（TCP/TLS/握手）与对话解耦 |
| 按键 | 背键单击 / 长按（重新配网）、前键单击 |

## 硬件与接线

| 外设 | 引脚 |
| --- | --- |
| 屏幕 ST7789（SPI2） | DAT0 `GPIO48`、PCLK `GPIO47`、CS `GPIO21`、DC `GPIO45`、RST `GPIO16`、背光 `GPIO40` |
| ES8311（I2C 0x18） | SCL `GPIO1`、SDA `GPIO0`；功放使能 `GPIO7` |
| I2S（标准模式） | MCLK `GPIO3`、BCLK `GPIO2`、WS `GPIO5`、DOUT `GPIO6`、DIN `GPIO4` |
| 按键 | 背键 `sw3`、前键（ADC Button） |

> 引脚定义集中在 `main/display/xiaozhi_lcd_tjpgd.c` 与 `main/vodio/xiaozhi_hard_codec.c`，换板子改这两处即可。

## 数据流

```
按键/上电
   └─ LVGL 初始化 → Wi-Fi 初始化 ──┬─ 未配网：屏幕二维码 → 手机配网
                                   └─ 已配网：等 IP → OTA/激活请求
                                                        ├─ 未激活：显示激活码
                                                        └─ 已激活：WebSocket hello
                                                                  ↑
  麦克风 → I2S → AFE/唤醒词 →(唤醒)→ 单声道重采样 → Opus 编码 → WS 上传
                                                                  ↓
  喇叭 ← I2S ← ES8311 ← Opus 解码 ← 环形缓冲 ← WS 下发 TTS 音频
```

## 目录结构

```
main/
├── main.c                    # 启动流程、事件回调、按键、net_task
├── CMakeLists.txt
├── common/common_types.h     # 全局设备/会话结构体（xiaozhi_websocket 等）
├── button/                   # IoT Button 封装
├── display/
│   ├── xiaozhi_lcd_tjpgd.c   # ST7789 SPI 初始化 + 刷屏回调
│   ├── xiaozhi_display.c     # LVGL 界面、二维码、提示、表情
│   └── font_ui_16_4.c        # 自动生成的 16px 中文字库子集（勿手改）
├── internet/
│   ├── xiaozhi_wifi.c        # Wi-Fi + BLE 配网 + 事件处理
│   ├── xiaozhi_active.c      # OTA/激活接口（HTTP + cJSON）
│   ├── xiaozhi_ws.c          # WebSocket 连接、hello、音频收发
│   └── xiaozhi_talk.c        # 对话状态机
└── vodio/
    ├── xiaozhi_hard_codec.c  # ES8311 / I2S 录音放音
    ├── xiaozhi_sr.c          # esp-sr AFE 唤醒 + VAD
    ├── xiaozhi_opus_encoder.c
    └── xiaozhi_opus_decoder.c

docs/
├── wifi_init.md              # 配网/联网初始化流程详解
├── debug-notes.md            # 调试记录
├── ui-final-preview.html     # UI 预览
└── ui-proposals.html         # UI 方案对比

tools/                        # esp-dl 补丁、字库子集生成脚本
BUGFIX_LOG.md                 # 逻辑层 bug 修复记录（表格）
partitions.csv                # 分区表
```

## 编译

### 1. 环境

* ESP-IDF **v5.3.1**（工具链 xtensa-esp-elf 13.2.0）
* Node.js（仅在重新生成字库时需要）

```powershell
. $env:IDF_PATH\export.ps1        # 例如 D:\Espressif\frameworks\esp-idf-v5.3.1\export.ps1
idf.py reconfigure                # 拉取组件（首次较慢）
```

### 2. esp-dl 兼容补丁（**必须**）

`esp-sr 2.6.2` 依赖的 `esp-dl 3.3.13` 用了 IDF 5.4 才有的 `MALLOC_CAP_SIMD`，在 5.3.1 下会编译失败：

```powershell
powershell -ExecutionPolicy Bypass -File tools\patch_esp_dl.ps1
```

（`managed_components/` 被删除或版本变化后需要重新执行；长期方案是升级到 IDF 5.4+）

### 3. 构建

```powershell
idf.py build
```

产物：`build/xiaozhi.bin`（约 3.2 MB）、`build/srmodels/srmodels.bin`（唤醒词模型，约 123 KB）

### 4. 中文字库

界面默认使用 `78/xiaozhi-fonts` 提供的 **`font_puhui_14_1`**（6650 字形，覆盖全部常用汉字），无需额外处理。

`tools/regen_font.ps1` 是**可选的** 16 px 子集字库生成脚本（产物 `main/display/font_ui_16_4.c`，当前未参与编译，需要时把 `.c` 加进 `main/CMakeLists.txt` 的 SRCS 并把界面字体换成 `&font_ui_16_4` 即可）。要点：必须带 `--no-compress`，否则在 `CONFIG_LV_USE_FONT_COMPRESSED` 未开时一个字都显示不出来。
## 烧录与分区

```powershell
idf.py -p COM10 flash monitor
```

分区表（8 MB，见 `partitions.csv`）：

| 分区 | 偏移 | 大小 | 用途 |
| --- | --- | --- | --- |
| nvs | 0x9000 | 16 KB | Wi-Fi/NVS |
| otadata | 0xd000 | 8 KB | OTA 状态 |
| phy_init | 0xf000 | 4 KB | RF 校准 |
| ota_0 | 0x10000 | 6 MB | 应用 |
| model | 0x610000 | 0x1F0000 | 唤醒词模型（spiffs） |

> 当前是**单 OTA 槽**（没有 ota_1），空间换稳定；要支持 ATA 升级需把 ota_0 缩到 3 MB 并加 ota_1。

## 使用流程

1. 首次上电 → 屏幕显示配网二维码；
2. 手机（微信/浏览器）扫码，连接 `PROV_xxxx` 热点，按提示选择家里 Wi-Fi；
3. 配网完成后设备自动重启并联网，向 OTA 接口请求设备状态：
   * 已激活 → `WebSocket 握手完成`，显示「待机中」；
   * 未激活 → 屏幕显示**激活码**，到 [xiaozhi.me](https://xiaozhi.me) 绑定设备 → 设备重启后自动进入对话。
4. 对着设备说「**你好小智**」唤醒，说完话后自动上传识别；
5. 服务器回复时屏幕显示字幕/表情，喇叭播放语音；说话时再喊唤醒词可**打断**。
6. 长按背键：重新配网（清 Wi-Fi 信息并重启）。

## 关键配置（sdkconfig）

| 配置 | 值 | 说明 |
| --- | --- | --- |
| `CONFIG_SPIRAM` | y | 8 MB PSRAM，Opus/缓冲/任务栈使用 |
| `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` | y | Wi-Fi 缓冲优先放 PSRAM，避免 BLE 断言 |
| `CONFIG_LV_COLOR_DEPTH` | 16 | RGB565 |
| `CONFIG_LV_FONT_FMT_TXT_LARGE` | y | 全字库字形的 32 位索引（xiaozhi-fonts 1.6 强制要求） |
| `CONFIG_LV_USE_QRCODE` | y | 配网二维码 |
| `CONFIG_SR_WN_WN9S_NIHAOXIAOZHI` | y | 唤醒词「你好小智」；**一个都不选时 srmodels.bin 只有 4 字节** |
| `CONFIG_BT_CTRL_BLE_MAX_ACT` | 3 | 降 BLE 连接数，省内部 RAM |

## 常见问题

| 现象 | 原因 / 处理 |
| --- | --- |
| `Could not open COM10` | 板子枚举不出串口（app 在 panic 重启）。按住 BOOT 点一下 RST 进下载模式再烧 |
| 上电就无限重启，日志有 `AFE_CONFIG: unknown character: m` | `afe_config_init()` 第一个参数必须是**大写** `"M"`（麦克风）/`"R"`/`"N"`，小写会返回 NULL，随后写空指针崩溃 |
| 唤醒没反应，`srmodels.bin` 只有 4 字节 | `menuconfig → ESP Speech Recognition` 里一个唤醒词都没勾 |
| 屏幕出现方块/缺字 | 用的字库里没有该字形：换 `font_puhui_14_1` 全字库，或跑 `tools/regen_font.ps1` 重新生成子集并登记进 CMakeLists |
| 编译报 `MALLOC_CAP_SIMD not declared` | 执行 `tools/patch_esp_dl.ps1` |
| `partitions tables occupies ... which does not fit in 8MB` | 调整 `partitions.csv`，各分区之和不能超过 0x800000 |
| 屏幕方向/镜像不对 | 改 `disp_cfg.rotation`（`swap_xy` / `mirror_x` / `mirror_y`），不要只改面板初始化 |

更多逻辑层问题的根因与修法见 [BUGFIX_LOG.md](BUGFIX_LOG.md)；配网流程细节见 [docs/wifi_init.md](docs/wifi_init.md)。

## 第三方组件

`espressif/button`、`espressif/qrcode`、`espressif/esp_lvgl_port`、`lvgl/lvgl 9.6`、`78/xiaozhi-fonts 1.6`、`espressif/esp_codec_dev`、`espressif/esp-sr 2.6`、`espressif/esp_audio_codec`、`espressif/esp_websocket_client`（由 IDF Component Manager 自动拉取，见 `main/idf_component.yml` 与 `dependencies.lock`）。

## 致谢

协议与思路参考 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)（同作者的硬件与音频方案），UI/字体/配网流程为本项目自行实现。

## 许可

仅供学习交流，未做量产验证；请勿用于商业或安全相关场景。
