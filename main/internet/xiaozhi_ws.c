#include "internet/xiaozhi_ws.h"
#include "common/common_types.h"
#include "esp_websocket_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "websocket";

/* 等待服务器 hello 的超时时间（毫秒） */
#define WS_HELLO_TIMEOUT_MS (5 * 1000)

/* 小智协议握手包：连接成功后第一条必须发这个，服务器回 hello 后才进入对话流程。
   内容固定，用常量而非 cJSON 拼装，省一次内存分配（内部 RAM 紧张）。 */
static const char *HELLO_MSG =
    "{\"type\":\"hello\",\"version\":1,\"transport\":\"websocket\","
    "\"features\":{\"mcp\":true},"
    "\"audio_params\":{\"format\":\"opus\",\"sample_rate\":16000,"
    "\"channels\":1,\"frame_duration\":60}}";

/*==================== 上下文 ====================*/
typedef struct
{
    esp_websocket_client_handle_t client;
    esp_timer_handle_t hello_timer;
    ws_notify_cb_t notify;
    volatile ws_state_t state;
    volatile bool hello_received;
    char session_id[40];
} ws_ctx_t;

static ws_ctx_t s_ctx = {0};

/*==================== 通用工具 ====================*/
static void log_error_if_nonzero(const char *message, int error_code)
{
    if (error_code != 0)
    {
        ESP_LOGE(TAG, "Last error %s: 0x%x", message, error_code);
    }
}

static void ws_set_state(ws_state_t st)
{
    if (s_ctx.state != st)
    {
        ESP_LOGI(TAG, "状态切换: %d -> %d", (int)s_ctx.state, (int)st);
        s_ctx.state = st;
    }
}

static void ws_notify(ws_notify_t event, int err_code, const char *text)
{
    if (s_ctx.notify != NULL)
    {
        s_ctx.notify(event, err_code, text);
    }
}

/*==================== 握手超时 ====================*/
static void ws_hello_timeout_cb(void *arg)
{
    (void)arg;

    /* 已经收到 hello 或已主动断开时，定时器残留不算超时 */
    if (s_ctx.state != WS_STATE_HELLO_SENT)
    {
        return;
    }

    ESP_LOGE(TAG, "等待服务器 hello 超时（%d 秒）", WS_HELLO_TIMEOUT_MS / 1000);
    ws_set_state(WS_STATE_FAILED);

    /* 先通知上层显示提示，再断开连接 */
    ws_notify(WS_NOTIFY_TIMEOUT, 0, NULL);

    if (s_ctx.client != NULL)
    {
        esp_websocket_client_stop(s_ctx.client);
    }

    ws_set_state(WS_STATE_IDLE);
}

static void ws_start_hello_timer(void)
{
    if (s_ctx.hello_timer != NULL)
    {
        esp_timer_stop(s_ctx.hello_timer); /* 防止重复启动报错 */
        esp_timer_start_once(s_ctx.hello_timer, (uint64_t)WS_HELLO_TIMEOUT_MS * 1000ULL);
    }
}

static void ws_stop_hello_timer(void)
{
    if (s_ctx.hello_timer != NULL && esp_timer_is_active(s_ctx.hello_timer))
    {
        esp_timer_stop(s_ctx.hello_timer);
    }
}

/*==================== 协议解析 ====================*/
static void ws_handle_hello(cJSON *root)
{
    cJSON *sid = cJSON_GetObjectItem(root, "session_id");
    cJSON *ap = cJSON_GetObjectItem(root, "audio_params");
    cJSON *sr = ap ? cJSON_GetObjectItem(ap, "sample_rate") : NULL;
    cJSON *fmt = ap ? cJSON_GetObjectItem(ap, "format") : NULL;

    if (cJSON_IsString(sid) && sid->valuestring != NULL)
    {
        strncpy(s_ctx.session_id, sid->valuestring, sizeof(s_ctx.session_id) - 1);
        s_ctx.session_id[sizeof(s_ctx.session_id) - 1] = '\0';
    }

    ESP_LOGI(TAG, "服务器 hello: session=%s format=%s sample_rate=%d",
             s_ctx.session_id,
             cJSON_IsString(fmt) ? fmt->valuestring : "(null)",
             cJSON_IsNumber(sr) ? sr->valueint : 0);

    if (cJSON_IsNumber(sr) && sr->valueint != 16000)
    {
        ESP_LOGW(TAG, "服务器采样率 %d 与本地 16000 不一致，音频可能变调", sr->valueint);
    }

    s_ctx.hello_received = true;
    ws_stop_hello_timer();
    ws_set_state(WS_STATE_READY);

    ws_notify(WS_NOTIFY_READY, 0, NULL);
}

static void ws_on_text(esp_websocket_event_data_t *data)
{
    /* 分片消息暂不支持：只处理一次就收全的完整包 */
    if (data->payload_offset != 0 || (data->payload_len > 0 && data->data_len < data->payload_len))
    {
        ESP_LOGW(TAG, "分片消息暂不支持: offset=%d len=%d total=%d",
                 data->payload_offset, data->data_len, data->payload_len);
        return;
    }

    /* data_ptr 没有 '\0' 结尾，必须用 ParseWithLength */
    cJSON *root = cJSON_ParseWithLength((const char *)data->data_ptr, data->data_len);
    if (root == NULL)
    {
        ESP_LOGW(TAG, "JSON 解析失败, len=%d", data->data_len);
        return;
    }

    cJSON *type = cJSON_GetObjectItem(root, "type");
    if (cJSON_IsString(type) == false)
    {
        ESP_LOGW(TAG, "消息缺少 type 字段");
        cJSON_Delete(root);
        return;
    }

    if (strcmp(type->valuestring, "hello") == 0)
    {
        ws_handle_hello(root);
    }
    else if (strcmp(type->valuestring, "stt") == 0)
    {
        /* 语音识别结果 */
        cJSON *text = cJSON_GetObjectItem(root, "text");
        if (cJSON_IsString(text) && text->valuestring != NULL)
        {
            ESP_LOGI(TAG, "识别结果: %s", text->valuestring);
            ws_notify(WS_NOTIFY_STT, 0, text->valuestring);
        }
    }
    else if (strcmp(type->valuestring, "tts") == 0)
    {
        /* tts 有多个阶段：start（整体开始）/ sentence_start（带字幕）/ stop（结束）。
           状态机靠 start 和 stop 判断"服务器是否正在说话" */
        cJSON *state = cJSON_GetObjectItem(root, "state");
        cJSON *text = cJSON_GetObjectItem(root, "text");
        const char *st = cJSON_IsString(state) ? state->valuestring : "";

        ESP_LOGI(TAG, "TTS state=%s", st);

        if (strcmp(st, "start") == 0)
        {
            ws_notify(WS_NOTIFY_TTS_START, 0, NULL);
        }
        else if (strcmp(st, "stop") == 0)
        {
            ws_notify(WS_NOTIFY_TTS_STOP, 0, NULL);
        }

        if (cJSON_IsString(text) && text->valuestring != NULL)
        {
            ESP_LOGI(TAG, "TTS 字幕: %s", text->valuestring);
            ws_notify(WS_NOTIFY_TTS_TEXT, 0, text->valuestring);
        }
    }
    else if (strcmp(type->valuestring, "llm") == 0)
    {
        ESP_LOGI(TAG, "收到 llm 消息");
    }
    else
    {
        /* 未知类型连同内容一起打出来：服务器的 error 消息就在这一类里，
           不看内容只知道"出错了"，不知道错在哪 */
        ESP_LOGW(TAG, "未知消息类型: %s，内容: %.*s",
                 type->valuestring, (int)data->data_len, (const char *)data->data_ptr);
    }

    /* 表情字段在不同版本协议里位置不一样（可能在 llm、也可能挂在 tts/stt 上），
       统一在这里提取，避免只从 llm 取而永远拿不到 */
    cJSON *emotion = cJSON_GetObjectItem(root, "emotion");
    if (cJSON_IsString(emotion) && emotion->valuestring != NULL)
    {
        ESP_LOGI(TAG, "表情: %s", emotion->valuestring);
        ws_notify(WS_NOTIFY_EMOTION, 0, emotion->valuestring);
    }

    cJSON_Delete(root);
}

static void ws_on_binary(esp_websocket_event_data_t *data)
{
    if (data->data_ptr == NULL || data->data_len <= 0)
    {
        return;
    }

    /* 诊断：每 20 帧打一次，确认服务器确实在发音频 */
    static uint32_t s_audio_frames = 0;
    s_audio_frames++;
    if ((s_audio_frames % 20) == 1)
    {
        ESP_LOGI(TAG, "收到音频帧 %d 字节（累计 %u 帧）",
                 data->data_len, (unsigned)s_audio_frames);
    }

    /* 分片音频先跳过：opus 单帧通常一两百字节，正常不会分片 */
    if (data->payload_offset != 0 || (data->payload_len > 0 && data->data_len < data->payload_len))
    {
        ESP_LOGW(TAG, "分片音频暂不支持: offset=%d len=%d total=%d",
                 data->payload_offset, data->data_len, data->payload_len);
        return;
    }

    RingbufHandle_t rb = xiaozhi_websocket.decoder_in_ring_h;
    if (rb == NULL)
    {
        return;
    }

    /* 超时写 0：缓冲满了就丢这一帧，绝不阻塞 websocket 任务。
       否则控制消息（stt/tts/abort）会被音频堵在后面，响应变迟钝 */
    if (xRingbufferSend(rb, data->data_ptr, (size_t)data->data_len, 0) != pdTRUE)
    {
        ESP_LOGW(TAG, "解码缓冲已满，丢弃音频帧 %d 字节", data->data_len);
    }
}

static void ws_on_data(esp_websocket_event_data_t *data)
{
    if (data == NULL || data->data_ptr == NULL)
    {
        return;
    }

    if (data->op_code == 0x1)
    {
        ws_on_text(data);
    }
    else if (data->op_code == 0x2)
    {
        ws_on_binary(data);
    }
}

/*==================== 连接事件 ====================*/
static void ws_on_connected(void)
{
    if (s_ctx.client == NULL)
    {
        return;
    }

    ws_set_state(WS_STATE_HELLO_SENT);

    int sent = esp_websocket_client_send_text(s_ctx.client, HELLO_MSG,
                                              strlen(HELLO_MSG), portMAX_DELAY);
    if (sent < 0)
    {
        ESP_LOGE(TAG, "发送 hello 失败: %d", sent);
        ws_set_state(WS_STATE_FAILED);
        ws_notify(WS_NOTIFY_ERROR, sent, NULL);
        return;
    }

    ESP_LOGI(TAG, "已发送 hello，%d 字节，等待服务器回应（%d 秒）",
             sent, WS_HELLO_TIMEOUT_MS / 1000);
    ws_start_hello_timer();
}

static void ws_on_disconnected(esp_websocket_event_data_t *data)
{
    ws_state_t prev = s_ctx.state;

    ws_stop_hello_timer();
    s_ctx.hello_received = false;
    ws_set_state(WS_STATE_IDLE);

    if (data != NULL)
    {
        log_error_if_nonzero("HTTP status code", data->error_handle.esp_ws_handshake_status_code);
        if (data->error_handle.error_type == WEBSOCKET_ERROR_TYPE_TCP_TRANSPORT)
        {
            log_error_if_nonzero("reported from esp-tls", data->error_handle.esp_tls_last_esp_err);
            log_error_if_nonzero("reported from tls stack", data->error_handle.esp_tls_stack_err);
            log_error_if_nonzero("captured as transport's socket errno", data->error_handle.esp_transport_sock_errno);
        }
    }

    /* 只有握手完成前就断掉才提示，超时路径已经提示过一次，这里不重复 */
    if (prev == WS_STATE_CONNECTING || prev == WS_STATE_HELLO_SENT)
    {
        ws_notify(WS_NOTIFY_DISCONNECTED, 0, NULL);
    }
}

static void ws_on_error(esp_websocket_event_data_t *data)
{
    int code = 0;
    if (data != NULL)
    {
        code = data->error_handle.esp_ws_handshake_status_code;
    }
    ESP_LOGE(TAG, "WEBSOCKET_EVENT_ERROR, code=%d", code);
    ws_notify(WS_NOTIFY_ERROR, code, NULL);
}

/*==================== 事件回调：只做分发 ====================*/
static void websocket_event_handler(void *handler_args, esp_event_base_t base,
                                    int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;

    esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;

    switch (event_id)
    {
    case WEBSOCKET_EVENT_BEGIN:
        ESP_LOGI(TAG, "EVENT_BEGIN");
        break;
    case WEBSOCKET_EVENT_CONNECTED:
        ws_on_connected();
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ws_on_disconnected(data);
        break;
    case WEBSOCKET_EVENT_DATA:
        ws_on_data(data);
        break;
    case WEBSOCKET_EVENT_ERROR:
        ws_on_error(data);
        break;
    case WEBSOCKET_EVENT_FINISH:
        ESP_LOGI(TAG, "EVENT_FINISH");
        break;
    default:
        break;
    }
}

/*==================== 对外接口 ====================*/
bool xiaozhi_ws_send_bin_if_ready(const void *data, size_t len)
{
    if (data == NULL || len == 0)
    {
        return false;
    }

    if (s_ctx.state != WS_STATE_READY || s_ctx.client == NULL)
    {
        return false;
    }

    int sent = esp_websocket_client_send_bin(s_ctx.client, (const char *)data,
                                             (int)len, portMAX_DELAY);
    if (sent < 0)
    {
        ESP_LOGE(TAG, "发送音频失败: %d", sent);
        return false;
    }
    return true;
}

bool xiaozhi_ws_send_text_if_ready(const char *json)
{
    if (json == NULL)
    {
        return false;
    }

    if (s_ctx.state != WS_STATE_READY)
    {
        ESP_LOGW(TAG, "握手未完成(state=%d)，丢弃消息: %.40s", (int)s_ctx.state, json);
        return false;
    }

    if (s_ctx.client == NULL)
    {
        return false;
    }

    int sent = esp_websocket_client_send_text(s_ctx.client, json, strlen(json), portMAX_DELAY);
    if (sent < 0)
    {
        ESP_LOGE(TAG, "发送失败: %d", sent);
        return false;
    }

    ESP_LOGI(TAG, "已发送 %d 字节: %.80s", sent, json);
    return true;
}

void xiaozhi_ws_set_notify_cb(ws_notify_cb_t cb)
{
    s_ctx.notify = cb;
}

bool xiaozhi_ws_is_ready(void)
{
    return s_ctx.state == WS_STATE_READY;
}

ws_state_t xiaozhi_ws_get_state(void)
{
    return s_ctx.state;
}

const char *xiaozhi_ws_get_session_id(void)
{
    return s_ctx.session_id;
}

void xiaozhi_ws_init(void)
{
    if (s_ctx.client != NULL)
    {
        ESP_LOGW(TAG, "已经初始化过，忽略重复调用");
        return;
    }

    /* 前置条件：WiFi 已连接、设备已激活（url / token 由 xiaozhi_active() 填充）。
       参数没就绪就直接返回，否则 strlen(NULL) 会当场 panic。 */
    if (xiaozhi_websocket.websoket_url == NULL || xiaozhi_websocket.websoket_token == NULL)
    {
        ESP_LOGE(TAG, "WebSocket 参数未就绪：请先完成 WiFi 连接与设备激活");
        ws_notify(WS_NOTIFY_ERROR, -1, NULL);
        return;
    }

    /* 超时定时器只创建一次，复用系统 esp_timer 服务，几乎不占内存 */
    if (s_ctx.hello_timer == NULL)
    {
        esp_timer_create_args_t targs = {
            .callback = ws_hello_timeout_cb,
            .arg = NULL,
            .name = "ws_hello_to",
        };
        if (esp_timer_create(&targs, &s_ctx.hello_timer) != ESP_OK)
        {
            ESP_LOGE(TAG, "创建 hello 超时定时器失败");
            s_ctx.hello_timer = NULL;
        }
    }

    /*==================== 创建客户端 ====================*/
    esp_websocket_client_config_t websocket_cfg = {};
    websocket_cfg.uri = xiaozhi_websocket.websoket_url;
    websocket_cfg.transport = WEBSOCKET_TRANSPORT_OVER_SSL;
    websocket_cfg.crt_bundle_attach = esp_crt_bundle_attach;
    websocket_cfg.reconnect_timeout_ms = 1000;
    websocket_cfg.network_timeout_ms = 1000;

    esp_websocket_client_handle_t client = esp_websocket_client_init(&websocket_cfg);
    if (client == NULL)
    {
        ESP_LOGE(TAG, "esp_websocket_client_init failed");
        ws_notify(WS_NOTIFY_ERROR, -1, NULL);
        return;
    }
    s_ctx.client = client;

    /*==================== 写入请求头 ====================*/
    /* "Bearer " 含空格共 7 字节，再加 token 长度和结尾 '\0' */
    size_t auth_header_str_len = strlen("Bearer ") + strlen(xiaozhi_websocket.websoket_token) + 1;
    char *auth_header_str = heap_caps_malloc(auth_header_str_len, MALLOC_CAP_SPIRAM);
    if (auth_header_str == NULL)
    {
        ESP_LOGE(TAG, "auth header alloc failed");
        esp_websocket_client_destroy(client);
        s_ctx.client = NULL;
        ws_notify(WS_NOTIFY_ERROR, -1, NULL);
        return;
    }
    snprintf(auth_header_str, auth_header_str_len, "Bearer %s", xiaozhi_websocket.websoket_token);

    esp_websocket_client_append_header(client, "Authorization", auth_header_str);
    esp_websocket_client_append_header(client, "Protocol-Version", "1");
    esp_websocket_client_append_header(client, "Device-Id",
                                       xiaozhi_websocket.Device_id ? xiaozhi_websocket.Device_id : "");
    esp_websocket_client_append_header(client, "Client-Id",
                                       xiaozhi_websocket.Client_id ? xiaozhi_websocket.Client_id : "");

    /*==================== 注册事件并启动 ====================*/
    esp_websocket_register_events(client, WEBSOCKET_EVENT_ANY, websocket_event_handler, client);

    ws_set_state(WS_STATE_CONNECTING);
    if (esp_websocket_client_start(client) != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_websocket_client_start failed");
        ws_set_state(WS_STATE_FAILED);
        ws_notify(WS_NOTIFY_ERROR, -1, NULL);
    }
}
