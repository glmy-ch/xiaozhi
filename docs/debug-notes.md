# 小智 ESP32-S3 项目调试记录

> 记录范围：2026-11-20 ~ 2026-12-04
> 硬件：ESP32-S3 (v0.2) + 8MB PSRAM (QUAD/80MHz) + 8MB Flash + ES8311
> 软件：ESP-IDF v5.3.1，xtensa-esp-elf 13.2.0，Python 3.11.2 (idf-python)
> 目标：麦克风采集 → AFE(唤醒+VAD) → OPUS 编码 → 解码 → 回放 全链路打通

---

## 目录

1. [构建系统与编译环境](#1-构建系统与编译环境)
2. [组件与依赖](#2-组件与依赖)
3. [编译期错误](#3-编译期错误)
4. [运行时崩溃与逻辑缺陷](#4-运行时崩溃与逻辑缺陷)
5. [业务逻辑问题](#5-业务逻辑问题)
6. [症状速查表](#6-症状速查表)
7. [标准构建脚本](#7-标准构建脚本)

---

## 1. 构建系统与编译环境

### 1.1 CMakeLists.txt 缺闭合引号

**现象**

```
CMake Error at main/CMakeLists.txt:3:
  Parse error.  Function missing ending ")".  Instead found unterminated
  string with text ")".
```

同时伴随 `Syntax Warning in cmake code at column 35: Argument not separated from preceding token by whitespace.`

**根因**

`main/CMakeLists.txt` 第 1 行：

```cmake
idf_component_register(SRCS "main.c" "./button/xiaozhi_button.c" "./internet/xiaozhi_wifi.c
                    INCLUDE_DIRS "." "./button" "./internet")
```

最后一个源文件路径**缺少结束双引号**。CMake 于是把后续所有内容（含 `INCLUDE_DIRS` 和 `)`）全部吞进这个字符串里，直到文件结束都没等到配对引号。

**修复**

```cmake
idf_component_register(
    SRCS "main.c"
         "button/xiaozhi_button.c"
         "internet/xiaozhi_wifi.c"
    INCLUDE_DIRS "."
                 "button"
                 "internet"
)
```

**教训**

看到 `unterminated string`，不要往下读，直接回到该语句所在行找**引号是否成对**。CMake 的报错行号常常是"字符串结束的位置"，不是真正出错的位置。

---

### 1.2 两个 ninja 抢同一个构建目录

**现象**

```
D:\Espressif\...\xtensa-esp-elf-ar.exe: unable to copy file
'esp-idf\espressif__esp-dl\libespressif__esp-dl.a'; reason: No such file or directory
ninja: build stopped: subcommand failed.
```

错误发生在 `ar qc`（归档静态库）这一步，且此前编译进度已到 96/109、101/109。

**根因**

同一个 `build/` 目录被**两个 ninja 进程同时构建**。一个执行 `cmake -E rm -f libxxx.a` 删除旧库的同时，另一个正在写它。进程快照证据：

| PID | 进程 | 启动时间 | 来源 |
|---|---|---|---|
| 28220 | ninja | 17:57:49 | 终端构建 |
| 29312 | ninja | 17:59:57 | VS Code 插件构建 |

**修复**

结束所有 `ninja` / `idf.py` / `cc1` / `ccache` / `xtensa-*-gcc` 进程，然后**只跑一次**构建。

```powershell
$toolNames = @('ninja','ccache','cc1','cc1plus','cmake',
               'xtensa-esp32s3-elf-gcc','xtensa-esp32s3-elf-g++',
               'xtensa-esp-elf-gcc','xtensa-esp-elf-g++',
               'xtensa-esp32s3-elf-ar','xtensa-esp-elf-ar')
Get-CimInstance Win32_Process | Where-Object {
    ($toolNames -contains $_.Name.Replace('.exe','')) -or
    ($_.Name -match '^python' -and $_.CommandLine -match 'idf\.py')
} | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
```

**教训**

构建目录**不是并发安全的**。构建被中断后，先确认没有残留进程，再重新构建。"再点一次试试"往往制造出新的、更难查的错误。

---

### 1.3 Git Bash 无法加载 ESP-IDF 环境

**现象**

```
ERROR: MSys/Mingw is not supported. Please follow the getting started guide
of the documentation to set up a supported environment
```

**根因**

`export.sh` 检测到 MSYS/MINGW 环境直接拒绝执行。ESP-IDF 在 Windows 上只支持 CMD / PowerShell。

**修复**

改用 PowerShell 加载：

```powershell
. "D:\Espressif\frameworks\esp-idf-v5.3.1\export.ps1"
```

**教训**

Windows 下 ESP-IDF 的所有操作走 PowerShell；Git Bash 只能做文件查看（`ls` / `grep` / `find`），不能做构建。

---

### 1.4 代理环境变量大小写重复导致 export.ps1 崩溃

**现象**

```
Start-Process : 已添加项。字典中的关键字:"HTTPS_PROXY"所添加的关键字:"https_proxy"
    + CategoryInfo : NotSpecified: (:) [Start-Process], ArgumentException
```

紧接着 `idf.py` 报：

```
Cannot import module "yaml". This usually means that "idf.py" was not spawned
within an ESP-IDF shell environment or the python virtual environment is corrupted.
```

**根因**

系统环境里同时存在：

```
HTTP_PROXY / http_proxy
HTTPS_PROXY / https_proxy
```

Windows 环境变量名本身**大小写不敏感**，PowerShell 构建环境块时这两个被视为同一个键 → 字典冲突 → `Start-Process` 抛异常 → 后续环境变量没被设置 → venv 未激活。

**修复**

加载前先归一化（只保留大写形式）：

```powershell
$hp  = [System.Environment]::GetEnvironmentVariable('HTTP_PROXY')
$hsp = [System.Environment]::GetEnvironmentVariable('HTTPS_PROXY')
$np  = [System.Environment]::GetEnvironmentVariable('NO_PROXY')
foreach ($n in 'http_proxy','https_proxy','HTTP_PROXY','HTTPS_PROXY','NO_PROXY') {
    Remove-Item -Path "Env:$n" -ErrorAction SilentlyContinue
}
$env:HTTP_PROXY  = $hp
$env:HTTPS_PROXY = $hsp
$env:NO_PROXY    = $np
```

**教训**

"环境变量已经设置好了"不等于"环境可用于构建"。出现 `Cannot import module "yaml"` 这类**看起来像 venv 损坏**的报错时，先看它上面有没有被忽略的 PowerShell 异常。

---

### 1.5 Python 版本与虚拟环境名不匹配

**现象**

```
ERROR: D:\Espressif\python_env\idf5.3_py3.13_env\Scripts\python.exe doesn't exist!
Please run the install script or "idf_tools.py install-python-env"
```

而实际存在的目录是 `idf5.3_py3.11_env`。

**根因**

`idf_tools.py export` 会**按当前 PATH 里的 `python` 版本**推导 venv 名（`idf{idf_ver}_py{major}{minor}_env`）。本机 PATH 首位是 WorkBuddy 注入的 Python 3.13.14，而 ESP-IDF 装的是 3.11.2 对应的 venv：

```
D:\Espressif\python_env\idf5.3_py3.11_env\pyvenv.cfg
  home = D:\Espressif\tools\idf-python\3.11.2
  version = 3.11.2
```

**修复**

把 IDF 自带的 Python 提到 PATH 最前：

```powershell
$env:PATH = "D:\Espressif\tools\idf-python\3.11.2;$env:PATH"
. "D:\Espressif\frameworks\esp-idf-v5.3.1\export.ps1"
```

**教训**

ESP-IDF 对 Python 版本敏感，**必须用它自带的解释器**，不要让系统的其它 Python 抢先。

---

## 2. 组件与依赖

### 2.1 `MALLOC_CAP_SIMD` 未定义（esp-dl 3.3.13 + IDF 5.3.1）

**现象**

```
.../espressif__esp-dl/vision/image/dl_image_process.cpp:516:85:
error: 'MALLOC_CAP_SIMD' was not declared in this scope; did you mean 'MALLOC_CAP_PID2'?
```

**根因**

`MALLOC_CAP_SIMD` 是 **ESP-IDF 5.4 才引入**的宏（P4 的 SIMD 内存能力位）。esp-dl 3.3.13 的 `idf_component.yml` 声明 `idf >= 5.3`，但源码实际用了 5.4 的宏 —— 声明与实际实现不一致，属于上游组件的兼容性缺陷。

在 IDF 5.3.1 的 `components/heap/include/esp_heap_caps.h` 中只有 `MALLOC_CAP_SPIRAM (1<<10)`、`MALLOC_CAP_INTERNAL (1<<11)`、`MALLOC_CAP_DEFAULT (1<<12)`，没有 SIMD。

**修复**

在两处源文件的 include 之后加降级定义：

```c
/* IDF < 5.4 没有 MALLOC_CAP_SIMD（P4 SIMD 专用），退化为 0 即可 */
#ifndef MALLOC_CAP_SIMD
#define MALLOC_CAP_SIMD (0)
#endif
```

涉及文件：

```
managed_components/espressif__esp-dl/vision/image/dl_image_process.cpp
managed_components/espressif__esp-dl/dl/tool/src/dl_tool.cpp
```

**风险提示**

`managed_components/` 由组件管理器托管。一旦 `idf_component.yml` 变更或执行 `idf.py fullclean` 后重新解析依赖，补丁可能被覆盖。**长期方案**：升级 IDF 到 5.4+，或把 esp-dl 拷贝到 `components/` 下自行维护。

---

### 2.2 类型/函数"引不到"的统一排查法

本轮遇到过三类"未定义"，本质完全不同：

| 报错 | 实际情况 | 结论 |
|---|---|---|
| `esp_opus_enc_config_t` 未定义 | 类型存在，但文件是 0 字节，没写 include | **缺 include** |
| `esp_acc_enc_process` 未定义 | 正确名是 `esp_aac_enc_process`（AAC 两个 a） | **拼写错误** |
| `esp_audio_frame_t` 未定义 | 全项目搜不到，该类型不存在 | **记忆错误** |

**通用三步排查**

```bash
# 1. 该类型/函数是否真的存在（按 typedef / 函数声明搜）
grep -rn "} esp_audio_.*_t;" managed_components/*/include/

# 2. 精确名字是否拼对（大小写敏感）
grep -rn "你要找的名字" managed_components/*/include/

# 3. 它所在目录有没有被组件导出
grep -n "INCLUDE_DIRS" -A10 managed_components/<组件名>/CMakeLists.txt

# 4. 预编译库里是否真的有这个符号（T = 已定义）
xtensa-esp32s3-elf-nm -g lib<组件>.a | grep <符号名>
```

**重要结论**

`main` 组件在 ESP-IDF 中**自动依赖所有组件**，所以一般不需要额外写 `REQUIRES`。依赖已满足却"引不到"，问题一定在 include 或拼写，不在依赖声明。

---

### 2.3 常用宏/类型定位速查（IDF 5.3.1）

| 符号 | 定义位置 |
|---|---|
| `MALLOC_CAP_SPIRAM (1<<10)` | `components/heap/include/esp_heap_caps.h:39` |
| `MALLOC_CAP_INTERNAL (1<<11)` | 同文件 `:40` |
| `MALLOC_CAP_DEFAULT (1<<12)` | 同文件 `:41` |
| `vad_state_t` | `esp-sr/include/esp32s3/esp_vad.h:39` |
| `xTaskCreatePinnedToCoreWithCaps` | `freertos/esp_additions/include/freertos/idf_additions.h:284` |
| `esp_audio_enc_in_frame_t` | `esp_audio_codec/include/encoder/esp_audio_enc.h:54` |
| `esp_audio_enc_out_frame_t` | 同文件 `:65` |
| `esp_audio_dec_out_frame_t` | `esp_audio_codec/include/decoder/esp_audio_dec.h:107` |
| 各编码器 `*_enc_process` | `esp_audio_codec/include/encoder/impl/esp_<codec>_enc.h` |

---

## 3. 编译期错误

### 3.1 函数"先使用后定义"

**现象**

```
error: 'xiaozhi_opus_decoder_run_tast' undeclared (first use in this function); did you mean ...
error: 'xiaozhi_opus_encoder_task' undeclared
```

**根因**

C 语言要求**先声明后使用**。两个 `.c` 文件里的顺序都是"第 19/35 行先拿来创建任务，第 22/39 行才定义函数"，而头文件只声明了 `_init`。

**修复**

在头文件补原型（推荐，便于跨文件复用）：

```c
// xiaozhi_opus_encoder.h
void xiaozhi_opus_encoder_init(void);
void xiaozhi_opus_encoder_task(void *arg);

// xiaozhi_opus_decoder.h
void xiaozhi_opus_decoder_init(void);
void xiaozhi_opus_decoder_run_tast(void *arg);
```

---

### 3.2 ringbuf API 的 x/v 前缀

**现象**

```
error: implicit declaration of function 'xRingbufferReturnItem';
did you mean 'vRingbufferReturnItem'?
```

**根因**

FreeRTOS ringbuffer 的命名约定：

- **`x` 前缀** = 有返回值（`xRingbufferSend`、`xRingbufferReceive`、`xRingbufferReceiveUpTo`）
- **`v` 前缀** = 返回 `void`（`vRingbufferReturnItem`）

归还项目这个动作没有返回值，所以只有 `vRingbufferReturnItem`，不存在 `x` 版本。

**教训**

同一份代码里 `vRingbufferReturnItem` 写对、另一处写成 `xRingbufferReturnItem`，说明是复制粘贴漏改。**报错里的 "did you mean" 通常就是答案，照抄即可。**

---

### 3.3 结构体指定初始化重复字段

**现象**

```
warning: initialized field overwritten [-Woverride-init]
```

**根因**

```c
.enable_dtx = false,
.enable_vbr = false,
.enable_vbr = false,   // 重复
```

**修复**

删掉重复项。若原本想写的是 `enable_fec`，补上正确字段名。

---

### 3.4 LVGL 9.6 弃用 flag 接口

**现象**

```
warning: 'lv_obj_remove_flag' is deprecated: Use the dedicated lv_obj_set_<flag>()
setters instead, e.g. lv_obj_set_hidden(obj, false). [-Wdeprecated-declarations]
```

**修复**

```c
// 改前
lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);

// 改后
lv_obj_set_hidden(obj, false);
lv_obj_set_hidden(obj, true);
```

**说明**

ESP-IDF 默认带 `-Wno-error=deprecated-declarations`，所以这只是警告、不阻塞构建。但 LVGL 10 会彻底移除旧接口，建议尽早替换。

---

### 3.5 定义了但没用的函数

**现象**

```
warning: 'net_task' defined but not used [-Wunused-function]
```

**根因**

`net_task` 定义在 `main.c:30`，但 `app_main` 里对应的 `xTaskCreate(net_task, ...)` 被注释掉了（`main.c:133`）。

**修复**

三选一：启用该任务、加 `(void)net_task;` 抑制、或整段注释掉函数定义。

**说明**

同样被 `-Wno-error=unused-function` 降级为警告，不阻塞构建。

---

### 3.6 `xTaskCreatePinnedToCoreWithCaps` 调不到

**现象**：`xtaskcreatePinnedTOcoreWithCaps` 未定义。

**两个原因叠加**

1. **大小写写错**：正确是 `xTaskCreatePinnedToCoreWithCaps`（`T`/`C`/`TO`/`C` 大写）。C 语言大小写敏感，这不是"笔误"，是另一个不存在的标识符。
2. **头文件没引**：`freertos/task.h` **不会**自动带出该函数（源码注释明确写着 `The idf_additions.h has not been included here yet`），必须显式 include。

**正确写法**

```c
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"      // ← 关键

xTaskCreatePinnedToCoreWithCaps(
    task_fn,                  // 任务函数
    "name",                   // 任务名
    4096,                     // 栈大小：单位是【字节】，不是 word
    NULL,                     // 参数
    5,                        // 优先级
    &handle,                  // 句柄
    1,                        // 绑定的核；tskNO_AFFINITY = 不绑
    MALLOC_CAP_SPIRAM         // 栈内存能力位
);
```

**两个易踩点**

- **栈深度单位是字节**。`4096` = 4 KB。按老习惯写 `1024` 以为是 4 KB 的话，实际只有 1 KB，跑几句就栈溢出。
- **任务栈放 PSRAM 有代价**：PSRAM 走 cache，访问比内部 RAM 慢。实时性敏感的任务（I2S 回调、AFE 处理）建议用 `MALLOC_CAP_INTERNAL`。

---

## 4. 运行时崩溃与逻辑缺陷

### 4.1 配置尺寸传错 → 空句柄 → LoadProhibited

**现象**

```
Guru Meditation Error: Core  0 panic'ed (LoadProhibited). Exception was unhandled.
PC      : 0x4207bcac  --- esp_audio_enc_get_frame_size
EXCVADDR: 0x00003e90

Backtrace: 0x4207bca9:0x3fca8830 0x4200b131:0x3fca8860 ...
--- 0x4200b131: xiaozhi_opus_encoder_init at xiaozhi_opus_encoder.c:29
--- 0x4200ae55: app_main at main.c:121
```

**根因**

```c
// 第 27 行：传了「通用编码器配置」的大小，而不是 opus 配置的大小
esp_opus_enc_open(&opus_cfg, sizeof(esp_audio_enc_config_t), &enc_handle);

// 第 29 行：open 已失败，handle 仍是 NULL，直接拿来解引用
esp_audio_enc_get_frame_size(enc_handle, &pcm_input_size, &opus_output_size);
```

`esp_opus_enc_open` 是 C 风格的 `void *cfg + cfg_sz` 接口，内部会校验尺寸，**对不上直接返回 `ESP_AUDIO_ERR_INVALID_PARAMETER`**，句柄保持 NULL。随后访问 `NULL + 0x3e90`（结构体成员偏移）→ `LoadProhibited`。

**修复**

```c
esp_audio_err_t ret = esp_opus_enc_open(&opus_cfg, sizeof(opus_cfg), &enc_handle);
if (ret != ESP_AUDIO_ERR_OK || enc_handle == NULL) {
    ESP_LOGE(TAG, "esp_opus_enc_open failed: %d", ret);
    return;
}

ret = esp_opus_enc_get_frame_size(enc_handle, &pcm_input_size, &opus_output_size);
if (ret != ESP_AUDIO_ERR_OK) {
    ESP_LOGE(TAG, "get_frame_size failed: %d", ret);
    esp_opus_enc_close(enc_handle);
    enc_handle = NULL;
    return;
}
```

**判读技巧**

`EXCVADDR` 是**小偏移**（如 `0x3e90`、`0x10`）时，基本可以判定是**空指针 + 结构体成员偏移**。真正的野指针通常是一个看起来像随机地址的大数。

---

### 4.2 编码任务：循环条件恒假

**问题代码**

```c
remain_size = in_frame.len;          // 剩余 = 整帧
while (remain_size < in_frame.len)   // 相等 → 条件假 → 循环体一次都不执行
{
    ...
}
// 直接拿未初始化的缓冲区去编码
```

**修复**

用"已填充量"做循环条件：

```c
size_t filled = 0;
while (filled < (size_t)in_frame.len)
{
    size_t read_size = 0;
    void *p = xRingbufferReceiveUpTo(xiaozhi_websocket.ringbuf_handle,
                                     &read_size, portMAX_DELAY,
                                     (size_t)in_frame.len - filled);
    if (p == NULL) continue;
    memcpy(pcm_data_buffer + filled, p, read_size);   // 目标是已填位置，长度是实际读到的
    filled += read_size;
    vRingbufferReturnItem(xiaozhi_websocket.ringbuf_handle, p);
}
```

**同时修掉的三个隐患**

| 隐患 | 说明 |
|---|---|
| `memcpy(NULL, ...)` | 原来 `uint8_t *p = NULL` 后直接 `memcpy(p, ...)`，写 0 地址 → HardFault |
| 长度用错字段 | `memcpy(dst, src, remain_size)` 用了"还差多少"而非"这次读到多少" → 越界读 |
| 未检查 process 返回值 | 失败时 `encoded_bytes` 无效，会把垃圾数据发出去 |

---

### 4.3 解码任务：三处缺陷

**原始代码的问题**

```c
while (to_decode_data_size > 0)
{
    esp_opus_dec_decode(...);                                    // ① 不检查返回值
    xiaozhi_hard_codec_play(buffer, output_pcm_frame.len);       // ② 用容量当长度
    input_raw_frame.buffer += input_raw_frame.consumed;
    input_raw_frame.len -= input_raw_frame.consumed;
    to_decode_data_size -= input_raw_frame.consumed;             // ③ consumed=0 时死循环
}
```

1. **把缓冲容量当解码长度播**：`len` 是"你给了多大缓冲"（8 KB），实际解码字节数在 `decoded_size`。结果每帧都播 8 KB，其中大量是上一帧残留。
2. **`consumed == 0` 时死循环**：`size_t` 无符号，减 0 不减，循环永不退出。
3. **`out_frame.len` 每轮未重置**：如果实现把 `len` 改小，下一轮会报 `BUFF_NOT_ENOUGH`。

**修复后的完整循环**

```c
while (input_raw_frame.len > 0)
{
    output_pcm_frame.len          = 8 * 1024;   /* 容量，每轮重置 */
    output_pcm_frame.decoded_size = 0;

    esp_audio_err_t ret = esp_opus_dec_decode(opus_dec_handle,
                                              &input_raw_frame,
                                              &output_pcm_frame,
                                              &dec_info);
    if (ret != ESP_AUDIO_ERR_OK && ret != ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
        ESP_LOGW(TAG, "decode failed: %d", ret);
        break;
    }

    if (output_pcm_frame.decoded_size > 0) {
        xiaozhi_hard_codec_play(output_pcm_frame.buffer,
                                output_pcm_frame.decoded_size);
    }

    if (input_raw_frame.consumed == 0) break;   /* 防死循环 */

    input_raw_frame.buffer += input_raw_frame.consumed;
    input_raw_frame.len    -= input_raw_frame.consumed;
}
```

**参考实现**

组件头文件 `esp_audio_dec.h` 的注释里就有一段标准写法，`raw.buffer += raw.consumed; raw.len -= raw.consumed;` —— 遇到解码/编码 API 不确定时，先读头文件顶部的示例代码。

---

### 4.4 烧录的是旧固件（最隐蔽的一类"改了没效果"）

**现象**

代码明明改了，板子行为不变；启动日志里：

```
app_init: Compile time: Dec  2 2026 15:03:26     ← 两天前
```

而当天已经是 12 月 4 日。

**根因**

构建**失败**（如 undeclared 错误）时，IDE 的烧录动作仍会拿 `build/` 里上一次成功的 bin 去烧。于是"改了代码 → 点烧录 → 现象没变"，其实新代码压根没进固件。

**排查方法**

烧录前先看构建是否 `Project build complete`，烧完核对启动日志的三项：

```
Compile time: <今天的时间>
App version:  <与 build 一致>
ELF file SHA256: <与本地 bin 一致>
```

**教训**

"改了没效果"优先怀疑**没烧进去**，其次才是逻辑问题。这个坑在本轮至少浪费了两轮排查。

---

## 5. 业务逻辑问题

### 5.1 喊唤醒词完全无反应

**两个原因**

**① 置位条件被一个从未赋值的回调挡死**

```c
if (wakenet_state == WAKENET_DETECTED && xiaozhi_websocket.wake_callback != NULL)
{
    xiaozhi_websocket.wake_flag = true;
    xiaozhi_websocket.wake_callback();
}
```

`wake_callback` 在全项目中**只有定义和调用，从未赋值**（grep 只有 3 处命中，无一赋值）。第二个条件恒假 → 即使识别成功，`wake_flag` 永远不会 true。

修复：把"置位"和"回调"解耦。

```c
if (wakenet_state == WAKENET_DETECTED)
{
    if (!xiaozhi_websocket.wake_flag) {
        ESP_LOGI(TAG, "唤醒词命中");
        xiaozhi_websocket.wake_flag = true;
    }
    if (xiaozhi_websocket.wake_callback != NULL) {
        xiaozhi_websocket.wake_callback();
    }
}
```

**② 检测模式与麦克风数量不匹配**

```c
afe_config_init("M", ...)                      // 单麦克风
afe_config->wakenet_mode = DET_MODE_2CH_95;    // 枚举值 3：2 channels
```

单通道数据喂给双通道检测模式，触发概率极低。单麦应使用：

```c
afe_config->wakenet_mode = DET_MODE_95;        // 枚举值 1：单通道，激进模式，从 PSRAM 加载
```

枚举定义（`esp-sr/include/esp32s3/esp_wn_iface.h`）：

```c
DET_MODE_90 = 0,      // 单通道，普通
DET_MODE_95 = 1,      // 单通道，激进
DET_MODE_2CH_90 = 2,  // 双通道，普通
DET_MODE_2CH_95 = 3,  // 双通道，激进
DET_MODE_3CH_90 = 4,  // 三通道
DET_MODE_3CH_95 = 5,
```

**③ 日志把有用信息冲没了**

每 32ms 打印一次 `检测到数据大小为：1024`，串口被刷屏，看不到 `wakeup_state`。改为**只在状态变化时打印**：

```c
static wakenet_state_t s_last_wakenet = WAKENET_NO_DETECT;
static vad_state_t     s_last_vad     = VAD_SILENCE;
if (wakenet_state != s_last_wakenet || vad_state != s_last_vad)
{
    ESP_LOGI(TAG, "wake=%d vad=%d size=%d",
             (int)wakenet_state, (int)vad_state, (int)result->data_size);
    s_last_wakenet = wakenet_state;
    s_last_vad     = vad_state;
}
```

---

### 5.2 完全不回放声音：两个条件互斥

**问题代码**

```c
if (xiaozhi_websocket.wake_flag == false && xiaozhi_websocket.last_vad_state == VAD_SPEECH)
{
    // 把音频送进 ringbuf → 编码 → 解码 → 播放
}
```

**根因：死条件**

`last_vad_state` 只在**唤醒之后**的分支里被更新：

```c
if (xiaozhi_websocket.wake_flag == true)      // ← 唤醒后才进这里
{
    xiaozhi_websocket.current_vad_state = vad_state;
    ...
    xiaozhi_websocket.last_vad_state = xiaozhi_websocket.current_vad_state;
}
```

于是：

- `wake_flag == false` 时 → `last_vad_state` 永远是初值 `VAD_SILENCE` → 第二个条件假
- `wake_flag == true` 时 → 第一个条件假

**两个条件互相排斥，任何时刻都不成立**。因此从来没有任何一帧音频被写进 `ringbuf_handle`，编码任务一直阻塞在 `xRingbufferReceiveUpTo`，喇叭自然全程安静。

**最终确定的业务语义**

> 先检测唤醒词，再检测人声；两者同时具备才播放。

```c
if (xiaozhi_websocket.wake_flag == true && vad_state == VAD_SPEECH)
{
    if (result->vad_cache_size > 0) {
        xRingbufferSend(xiaozhi_websocket.ringbuf_handle,
                        result->vad_cache, result->vad_cache_size, portMAX_DELAY);
    }
    xRingbufferSend(xiaozhi_websocket.ringbuf_handle,
                    processed_audio, result->data_size, portMAX_DELAY);
}
```

**关键点**：条件里用**局部变量 `vad_state`**（本帧判定结果），不要用 `last_vad_state`（跨帧状态、且更新受 `wake_flag` 约束）。这是上面那个死条件的根源。

---

### 5.3 状态回调比较符写反

```c
// 注释：「vad 状态改变回调函数」
if (xiaozhi_websocket.current_vad_state == xiaozhi_websocket.last_vad_state)
{
    xiaozhi_websocket.vad_channged_callback();   // 状态没变时才回调
}
```

**修复**：`==` → `!=`。

---

### 5.4 待处理的设计问题（暂未修改）

| 问题 | 影响 | 建议 |
|---|---|---|
| `wake_flag` 置 true 后永不复位 | 唤醒一次后，之后所有语音都被播放，无需再喊唤醒词 | 一句话结束（VAD 回落）后复位，或加"唤醒后 N 秒超时" |
| 唤醒词本身被一起播放 | 听到先冒出半句"你好小智" | 检测到唤醒词那一帧 `continue`，从下一帧开始送 |
| `vad_cache` 每帧重复发送 | 每句话开头重复抖一下 | 用独立的 `s_in_speech` 标记，只在语音起始那一帧补发 |
| 播放阻塞解码任务 | `xiaozhi_hard_codec_play` 播 60ms 就占 60ms，采集快于播放时延迟累积 | 播放单独开任务 + 队列 |
| `vad_min_speech_ms = 128` | 偏小，噪声容易误触发 | 对话场景建议 200~300ms |

---

## 6. 症状速查表

| 症状 | 首先检查 |
|---|---|
| `Parse error / unterminated string` | 该语句引号是否成对 |
| `ar: unable to copy file ... No such file or directory` | 是否有多个 ninja 并发构建 |
| `MSys/Mingw is not supported` | 是否在 Git Bash 里执行（改用 PowerShell） |
| `Cannot import module "yaml"` / venv 不存在 | 代理变量大小写重复、PATH 里 Python 版本不对 |
| `'XXX' was not declared in this scope` | 头文件有没有引；组件 `INCLUDE_DIRS` 有没有导出该路径 |
| `implicit declaration ... did you mean YYY` | 函数拼写/大小写错误，按提示改 |
| `Guru Meditation (LoadProhibited)` + 小 `EXCVADDR` | 空指针解引用，追 handle 是否创建成功 |
| 改了代码没效果 | 看启动日志 `Compile time` 是不是今天 |
| 唤醒无反应 | `wake_callback` 是否注册；`wakenet_mode` 与麦克风数量是否匹配 |
| 有数据但不播放 | 音频是否真的进了 ringbuf；解码是否用 `decoded_size`；`consumed` 是否为 0 |
| 结构体成员访问崩溃 | `open` 的 `cfg_sz` 是否传了对应的具体配置类型大小 |

---

## 7. 标准构建脚本

PowerShell，可直接保存为 `build.ps1`：

```powershell
$ErrorActionPreference = 'Continue'

# 1. 归一化代理变量（避免大小写重复导致 export.ps1 崩溃）
$hp  = [System.Environment]::GetEnvironmentVariable('HTTP_PROXY')
$hsp = [System.Environment]::GetEnvironmentVariable('HTTPS_PROXY')
$np  = [System.Environment]::GetEnvironmentVariable('NO_PROXY')
foreach ($n in 'http_proxy','https_proxy','HTTP_PROXY','HTTPS_PROXY','NO_PROXY') {
    Remove-Item -Path "Env:$n" -ErrorAction SilentlyContinue
}
$env:HTTP_PROXY  = $hp
$env:HTTPS_PROXY = $hsp
$env:NO_PROXY    = $np

# 2. 使用 IDF 自带的 Python 3.11（不要用系统 Python）
$env:PATH = "D:\Espressif\tools\idf-python\3.11.2;$env:PATH"

# 3. 加载 IDF 环境
. "D:\Espressif\frameworks\esp-idf-v5.3.1\export.ps1" | Out-Null

# 4. 确认没有残留构建进程（构建目录不是并发安全的）
$n = @(Get-Process ninja -ErrorAction SilentlyContinue).Count
if ($n -gt 0) {
    Write-Output "检测到 $n 个 ninja 进程，请先关闭其它构建窗口"
    exit 1
}

# 5. 构建
idf.py -C D:\xuexi\xiangmu\xiaozhi build
```

---

## 附：全链路数据流（当前实现）

```
麦克风 → ES8311 → I2S (16k/16bit/立体声读，混成单声道)
    ↓
AFE feed/fetch  [deps: WakeNet(wn9s_nihaoxiaozhi) + VAD(WebRTC)]
    ↓  wake_flag==true && vad_state==SPEECH
ringbuf_handle (8KB, BYTEBUF)
    ↓  每帧 1024B(32ms)，凑满 1920B(60ms) 再编码
OPUS encoder  [esp_opus_enc_process, 16k/mono/60ms/32kbps]
    ↓
encoder_out_ring_h (16KB)
    ↓
encoder_decoder_test_task（测试转发）
    ↓
decoder_in_ring_h (16KB)
    ↓
OPUS decoder  [esp_opus_dec_decode]
    ↓
xiaozhi_hard_codec_play (16k/16bit mono → 复制成 L/R → I2S TX)
    ↓
喇叭
```

---

*文档由调试过程整理，遇到新问题时建议直接追加到对应章节，保持"现象 → 根因 → 修复 → 教训"的四段式结构。*
