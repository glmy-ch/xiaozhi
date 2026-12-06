# Wi-Fi 初始化流程说明

> 源码：`main/internet/xiaozhi_wifi.c`（324 行）。行号对应当前版本。
> 一句话：**准备基础设施 → 查设备是否配过网 → 走两条分支之一 → 之后全靠事件回调干活。**

## 0. 全局设施

| 符号 | 位置 | 作用 |
|---|---|---|
| `s_wifi_event_group` | :3 | 事件组，给别的任务当“已联网”信号旗 |
| `WIFI_CONNECTED_BIT`（BIT0） | :5 | 旗子本身，`wait_connected()` 等它 |
| `retries` | :8 | 配网失败次数，达到 5 次重置配网状态机 |

## 1. 初始化主干 `xiaozhi_wifi_init()`（:184-229）

| 行号 | 调用 | 作用 |
|---|---|---|
| :187 | `xiaozhi_wifi_NVC_init()` | NVS 初始化，处理 `NO_FREE_PAGES` / `NEW_VERSION_FOUND` 时先 erase（:11-19） |
| :189 | `xEventGroupCreate()` | 创建事件组 |
| :191 | `esp_netif_init()` | 初始化网络协议栈（lwIP） |
| :193 | `esp_event_loop_create_default()` | 创建默认事件循环，所有事件从这里派发 |
| :194 | `esp_netif_create_default_wifi_sta()` | 创建 STA 网卡对象 |
| :197 | `esp_wifi_init(&cfg)` | 初始化 Wi-Fi 驱动（`WIFI_INIT_CONFIG_DEFAULT()`） |
| :204-229 | `esp_event_handler_instance_register()` ×5 | 注册事件回调（见下表） |

> 注册完回调后代码立刻往下走；真正干活发生在事件到来时（Wi-Fi 驱动线程 / 事件循环线程里）。

### 注册的 5 个事件处理器

| 事件基 | 监听 | 处理内容 |
|---|---|---|
| `WIFI_EVENT` | 任意 | Wi-Fi 启动 / 断开 |
| `IP_EVENT` | `IP_EVENT_STA_GOT_IP` | 拿到 IP —— **“联网成功”的唯一可靠信号** |
| `WIFI_PROV_EVENT` | 任意 | 配网进程：开始 / 收到凭据 / 失败 / 成功 / 结束 |
| `PROTOCOMM_TRANSPORT_BLE_EVENT` | 任意 | 配网蓝牙连接、断开（只打日志） |
| `PROTOCOMM_SECURITY_SESSION_EVENT` | 任意 | 配网安全会话（只打日志） |

## 2. 分支判断（:230-300）

```c
wifi_prov_mgr_config_t config = {
    .scheme = wifi_prov_scheme_ble,                              // 用 BLE 做配网通道
    .scheme_event_handler = WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM, // 配网结束释放蓝牙内存
};
wifi_prov_mgr_init(config);                    // :235
wifi_prov_mgr_is_provisioned(&provisioned);    // :239 查 NVS 有没有配网记录
```

`is_provisioned` 就是问 NVS：**“这台设备以前配过 Wi-Fi 吗？”** 结果决定两条完全不同的启动路径。

### 路径 A：没配过网（:241-294）→ BLE 配网

1. `get_device_service_name()`（:21-28）→ 蓝牙名 `PROV_XXXXXX`（MAC 后 3 字节）。
2. `security = WIFI_PROV_SECURITY_1`、`pop = "abcd1234"`（:248-251）→ 手机配网时要出示 PoP。
3. `custom_service_uuid[16]`（:255-274）→ 蓝牙广播的服务 UUID，注释 `LSB <----> MSB` 表示**低字节在前**。
4. `wifi_prov_mgr_endpoint_create("custom-data")`（:277）→ 注册自定义数据通道。
5. `wifi_prov_mgr_start_provisioning(...)`（:285）→ **启动 BLE 广播后立即返回**（异步）。
6. `wifi_prov_print_qr(...)`（:293）→ 生成 JSON payload 并画到屏幕（:29-55）：

```json
{"ver":"v1","name":"PROV_XXXXXX","pop":"abcd1234","transport":"ble"}
```

> 这个分支**不调用 `wifi_init_sta()`**：配网管理器收到手机发来的 SSID/密码后，自己会 `esp_wifi_set_config` + `esp_wifi_connect`。

### 路径 B：配过网（:295-300）→ 直接连

```c
wifi_prov_mgr_deinit();   // 不再需要配网管理器，连蓝牙内存一起释放，省 RAM
wifi_init_sta();          // :57-62 只做 esp_wifi_set_mode(STA) + esp_wifi_start()
```

`wifi_init_sta()` 里**没有** `esp_wifi_connect()`：真正的连接发生在 `WIFI_EVENT_STA_START` 回调里（:74）。

## 3. 事件回调 `event_handler()`（:65-182）

| 事件 | 行号 | 动作 |
|---|---|---|
| `WIFI_EVENT` + `STA_START` | :71-76 | `esp_wifi_connect()` |
| `WIFI_EVENT` + `STA_DISCONNECTED` | :77-82 | 再次 `esp_wifi_connect()`（无限重连） |
| `IP_EVENT` + `GOT_IP` | :84-98 | 置位 `WIFI_CONNECTED_BIT`、打印 IP、清二维码 |
| `WIFI_PROV_EVENT` + `START` | :107-109 | 打日志 |
| `WIFI_PROV_EVENT` + `CRED_RECV` | :110-118 | 打印收到的 SSID / 密码 |
| `WIFI_PROV_EVENT` + `CRED_FAIL` | :119-133 | `retries++`；≥5 次调 `wifi_prov_mgr_reset_sm_state_on_failure()` |
| `WIFI_PROV_EVENT` + `CRED_SUCCESS` | :134-139 | 打日志（`retries = 0` 被 `#ifdef CONFIG_EXAMPLE_RESET_PROV_MGR_ON_FAILURE` 包住，该宏未定义 → 实际不会清零） |
| `WIFI_PROV_EVENT` + `END` | :136-142 | `wifi_prov_mgr_deinit()`、清二维码 |
| `PROTOCOMM_*` | :151-181 | 只打日志 |

## 4. 时序

**没配过网（首次上电）**

```
xiaozhi_wifi_init()
  └─ start_provisioning() 就绪 ──┐   ← 函数立刻返回，后面的代码继续跑
                                 │
   屏幕显示二维码 ◄───────────────┘
   手机 BLE 连上 → 发 SSID/密码 → CRED_RECV → CRED_SUCCESS
   配网管理器内部连接 Wi-Fi
   → IP_EVENT_STA_GOT_IP：旗子置位、清二维码
   → WIFI_PROV_END：wifi_prov_mgr_deinit()
```

**配过网（以后每次上电）**

```
is_provisioned == true
  → wifi_prov_mgr_deinit() → esp_wifi_start()
  → WIFI_EVENT_STA_START → esp_wifi_connect()
  → （若干秒）→ IP_EVENT_STA_GOT_IP：旗子置位、清二维码
```

## 5. 对外接口

| 函数 | 位置 | 说明 |
|---|---|---|
| `xiaozhi_wifi_wait_connected(uint32_t timeout_ms)` | :305-317 | 等 `WIFI_CONNECTED_BIT`，`portMAX_DELAY` = 无限等，返回 bool。**给别的任务做“联网后才干活”的同步点** |
| `xiaozhi_wifi_reset(void)` | :319-324 | `esp_wifi_restore()` 擦凭据 + `esp_restart()`；长按背键回调里调用 |

## 6. 易误读的地方

1. **`"wifi_init_sta finished."` 那条日志有误导性**：:75、:81 在 `STA_START` / `DISCONNECTED` 时就打印，:301 在函数末尾打印。它**不代表已联网**，只代表“执行到了这里”。
   —— 之前“没联网就发 HTTP → DNS EAI_FAIL(202)”就是这么被误判的。
2. **`start_provisioning()` 返回 ≠ 配网成功**：它只表示“广播开始了”。此后的任何“立刻读 IP / 立刻发 HTTP”都必然失败，必须等 `GOT_IP` 或 `provisioned` 变 true。
3. **`retries` 不清零**：:136-138 的清零代码需要 `CONFIG_EXAMPLE_RESET_PROV_MGR_ON_FAILURE`，工程里没开，所以成功配网后失败计数会残留。
4. **UUID 是硬编码的**（:255-274）：所有同固件设备 BLE 服务 UUID 相同，多设备同时配网时手机端不好区分；用 MAC 派生（`uuid128_from_mac_raw()`）更稳。

## 7. 屏幕提示约定

- 旧的 `xiaozhi_display_show_message()`（清屏 + 全屏背景 + 居中一行字）**已删除**：定义（`xiaozhi_display.c`）、声明（`xiaozhi_display.h`）、调用（`xiaozhi_wifi.c` 的 `GOT_IP` / `PROV_END` 分支）全部移除。它在配网/联网流程里会清掉整屏对象，和二维码、后续界面重复冲突。
- 现在统一用 `xiaozhi_display_show_string(const char *text, uint32_t color, uint32_t time)`：只改 `xiaozhi_lvgl_init()` 里创建的那个居中 label 的文字与颜色，不重建对象；`time` 是毫秒（内部 `vTaskDelay`，调用方注意别在事件回调里用大值阻塞）。
- 配网/联网事件回调里现在只做 `xiaozhi_display_wifi_qrcode_clear()`，不再自动贴状态文字；需要提示时由业务代码自己调 `show_string`。
- 已知隐患：`xiaozhi_display.c:65` 写的是 `lv_obj_t *text_label = lv_label_create(screen);`，把文件作用域的全局 `text_label` **遮蔽**了 → `show_string` 拿到的是 NULL。应改成 `text_label = lv_label_create(screen);`（去掉左边的 `lv_obj_t *`）。

