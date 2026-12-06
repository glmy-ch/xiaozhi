# BUGFIX LOG

只记**逻辑 / 算法层面**的问题（时序、状态、内存、选型、数据结构）；语法错误、缺头文件这类不记。同一个问题只写一次，新问题追加到末尾。

| 日期 | 现象 | 做法 |
| --- | --- | --- |
| 2026-11-21 | 屏幕内容转 90°、大片白底 | `disp_cfg` 的 hres/vres 写反且 rotation 全 false（esp_lvgl_port 会覆盖面板方向），改回 320×240 并设 `swap_xy=true, mirror_x=true` |
| 2026-11-21 | SPI 屏上 `lvgl_port_add_disp_rgb()` 一运行就崩 | 那是 RGB 面板专用，改 `lvgl_port_add_disp()`；`io_handle` 必须是全局变量（内部 assert 依赖它） |
| 2026-11-21 | `full_refresh`/`direct_mode` 返回 ESP_ERR_INVALID_ARG | 二者要求整屏缓冲，部分缓冲（320×10）下必须关掉 |
| 2026-11-22 | BLE 配网启动即断言（btc_config_lock 里 mutex 为 NULL） | 内部 RAM 紧张导致 `xSemaphoreCreateMutex` 失败；开 `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`、`BT_CTRL_BLE_MAX_ACT` 6→3，并加 heap 打点定位 |
| 2026-11-22 | 配网二维码画出来立刻消失 | main 里 wifi 初始化后马上调 clear，且 demo 全屏背景在其后创建覆盖；删掉这句 clear，改由配置/联网事件回调清除并显示状态 |
| 2026-11-22 | 在 main 任务里直接调 lv_* 有竞争风险 | LVGL 不是线程安全的，所有 lv_* 调用必须包 `lvgl_port_lock(0)` / `lvgl_port_unlock()` |
| 2026-11-23 | `esp_http_client_set_header` 触发 LoadProhibited（EXCVADDR 0x20） | client 仍是 NULL 就设 header；应先调 `xiaozhi_active()` 建 client 并判 NULL，且 HTTP 请求要等拿到 IP 后再发 |
| 2026-11-24 | 16 字节二进制 UUID 用 `nvs_set_str/nvs_get_str` 存取 | 字符串 API 会按 '\0' 截断（越界读且数据错乱），二进制要用 `nvs_set_blob/nvs_get_blob`；由 MAC 派生的 UUID 可干脆不落 NVS |
| 2026-11-27 | 字体函数 font_emoji_64_init 被当成字体对象传给 LVGL | 取到的是函数地址，按 `lv_font_t*` 解引用就 LoadStoreError 重启；要么传字体对象 `&font_ui_16_4`，要么调 `font_emoji_64_init()` 拿指针并判 NULL |
| 2026-11-27 | 文本对齐用了 LV_ALIGN_*（对象对齐枚举） | 内文对齐要用 `LV_TEXT_ALIGN_*`，两套数值不同，编译不报错但文字看着没居中 |
| 2026-11-27 | 用 78/xiaozhi-fonts 的 basic 字库（全库只有 487 个汉字）导致文案出现方块 | 改用 `ttf/puhui-common.ttf` + lv_font_conv 生成只含工程用字的 16px 子集 `font_ui_16_4`（源码 109 KB，净增约 8 KB flash），CMakeLists 注册 + `LV_FONT_DECLARE` 引用 |
| 2026-11-27 | 换字库后整屏一个字都不显示 | lv_font_conv 默认输出压缩点阵（`.bitmap_format = 1`），而 `CONFIG_LV_USE_FONT_COMPRESSED` 未开，LVGL 解不出字形；生成时加 `--no-compress`（或 menuconfig 开压缩支持），结果应为 `.bitmap_format = 0` |
| 2026-11-27 | 未激活的提示永远不打印 | 判断写在 app_main 里、早于 net_task 中的 `xiaozhi_active()` 请求解析，`active_flag` 还是默认 false；把判断移到 net_task 里请求返回之后（`if (!active_flag)` 表示未激活），并真正 `ESP_LOGE` + 屏幕显示激活码 |
| 2026-11-30 | 界面出现方块（缺字）+ 两行文案与副标题重叠 | 子集字库只含生成时刻源码里的字符，后加文案（到/官方/控制台/：等）缺字 → 扫描全部源码并按 TTF 实际 cmap 过滤后重新生成（`--no-compress`，483 字，28% 空闲）；两行主文案与副标题间距只有 1px → emoji `-52`、主文案 `+26`、副标题 `+64` |
| 2026-12-01 | esp-sr 2.6.2 依赖的 esp-dl 用了 IDF 5.4 才有的 MALLOC_CAP_SIMD，5.3.1 下编不过 | 在 `managed_components/espressif__esp-dl` 的 `dl_tool.cpp`、`dl_image_process.cpp` 顶部加 `#ifndef MALLOC_CAP_SIMD` / `#define MALLOC_CAP_SIMD (0)`；组件重装后补丁会丢，长期应升 IDF 5.4+ |
| 2026-12-01 | 唤醒词收不到正确音频、AFE 无法识别 | I2S/codec 按立体声打开、AFE 的 `input_format="M"` 是单声道：`xiaozhi_hard_codec_record()` 改为先读立体声再把 L/R 平均成单声道 |
> 流程说明不在本表：Wi-Fi 配网 / 联网的初始化流程见 [docs/wifi_init.md](docs/wifi_init.md)。
| 2026-12-01 | `afe_config_init()` 第一个参数写成小写 "m"，上电即 StoreProhibited 无限重启（EXCVADDR 0x2c） | 日志里 `AFE_CONFIG: unknown character: m` 说明输入格式只认大写；返回 NULL 后又直接写 `afe_config->vad_min_noise_ms`。改为 `"M"`，并对 models/afe_config/afe_handle/afe_data 判空 |
| 2026-12-01 | 唤醒词完全无反应，`srmodels.bin` 只有 4 字节 | menuconfig 里 `CONFIG_SR_WN_*` 一个都没选，模型分区里没有模型；勾选 `wn9s_nihaoxiaozhi` 后 srmodels.bin 约 123 KB，烧录时需写到 0x610000 |

> 流程说明不在本表：Wi-Fi 配网 / 联网的初始化流程见 [docs/wifi_init.md](docs/wifi_init.md)。
