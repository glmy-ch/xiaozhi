#include "internet/xiaozhi_active.h"
#include "esp_crt_bundle.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "cJSON.h"
static const char *TAG = "HTTP_CLIENT";
#define MAX_HTTP_OUTPUT_BUFFER 2048
xiaozhi_websocket_t xiaozhi_websocket;
esp_http_client_handle_t client;
// 获取数据的累加值，计算一共收到多少数据
static uint32_t total_len = 0;
// Http 事件的回调函数
esp_err_t _http_event_handler(esp_http_client_event_t *evt)
{
    static char *output_buffer; // Buffer to store response of http request from event handler
    static int output_len;      // Stores number of bytes read
    switch (evt->event_id)
    {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        // 获取到请求头数据后将请求头的数据长度保存起来，用来创建数据缓冲区
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER, key=%s, value=%s", evt->header_key, evt->header_value);
        if (strcmp(evt->header_key, "Content-Length") == 0)
        {
            // 获取到请求头中的Content-Length字段的值，并保存起来
            output_len = atoi(evt->header_value);
            // 创建数据缓冲区
            output_buffer = (char *)malloc(output_len + 1); // 由于malloc的内存不会分配"\0"
            output_buffer[output_len] = '\0';               // 将最后一个字节设计为空字符
            evt->data_len = output_len;
        }
        break;
    case HTTP_EVENT_ON_DATA:
        if (output_buffer == NULL)
        { // 没有 Content-Length 时自建
            output_buffer = malloc(MAX_HTTP_OUTPUT_BUFFER + 1);
            if (output_buffer == NULL)
                break;
            output_len = MAX_HTTP_OUTPUT_BUFFER;
        }
        int space = output_len - (int)total_len; // 还能装多少
        int n = MIN((int)evt->data_len, space);  // 只拷贝装得下的部分
        if (n > 0)
        {
            memcpy(output_buffer + total_len, evt->data, n);
            total_len += n;
            output_buffer[total_len] = '\0'; // 保证末尾有 '\0'
        }
        break;
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        if (output_buffer != NULL)
        { // 解析JSON数据
            xiaozhi_active_parse(output_buffer, (int)total_len);
            // 将获取到的数据打印出来
            ESP_LOGI(TAG, "%.*s", (int)total_len, output_buffer);
            // Response is accumulated in output_buffer. Uncomment the below line to print the accumulated response
            // ESP_LOG_BUFFER_HEX(TAG, output_buffer, output_len);
            free(output_buffer);
            output_buffer = NULL;
        }
        output_len = 0;
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "HTTP_EVENT_DISCONNECTED");
        int mbedtls_err = 0;
        esp_err_t err = esp_tls_get_and_clear_last_error((esp_tls_error_handle_t)evt->data, &mbedtls_err, NULL);
        if (err != 0)
        {
            ESP_LOGI(TAG, "Last esp error code: 0x%x", err);
            ESP_LOGI(TAG, "Last mbedtls failure: 0x%x", mbedtls_err);
        }
        if (output_buffer != NULL)
        {
            free(output_buffer);
            output_buffer = NULL;
        }
        output_len = 0;
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
        esp_http_client_set_header(evt->client, "From", "user@example.com");
        esp_http_client_set_header(evt->client, "Accept", "text/html");
        esp_http_client_set_redirection(evt->client);
        break;
    }
    return ESP_OK;
}
// 发送HTTP请求到小智服务器
void xiaozhi_active(void)
{

    esp_http_client_config_t config = {
        .host = "api.tenclass.net",
        .path = "/xiaozhi/ota/",
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .event_handler = _http_event_handler,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .method = HTTP_METHOD_POST, // 设置HTTP请求方法为POST
    };
    client = esp_http_client_init(&config);
    if (client == NULL)
    {
        ESP_LOGE(TAG, "esp_http_client_init failed");
    }
    // 设置请求头
    xiaozhi_active_header();
    // 设置请求体
    xiaozhi_active_request();
    // 发送最终的请求数据
    esp_err_t err = esp_http_client_perform(client);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_http_client_perform failed: %s", esp_err_to_name(err));
    }
    /* 必须释放：否则 TLS 会话、收发缓冲、证书校验占用的内部 RAM（约 18 KB）不会归还，
       随后创建 WebSocket 任务会因 internal heap 不足而失败。
       实测：不 cleanup 时 internal 只剩 8 KB，WebSocket 报 "Error create websocket task"。 */
    esp_http_client_cleanup(client);
    client = NULL;
}

uint8_t mac[6];
char mac_str[18];
// 创建HTTP协议的头数据
void xiaozhi_active_header(void)
{
    if (client == NULL)
    {
        ESP_LOGE(TAG, "esp_http_client_init failed");
    }
    // 设置HTTP头数据
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Host", "api.tenclass.net");
    esp_http_client_set_header(client, "User-Agent", "bread-compact-wifi-128x64/1.0.1");
    // 获取设备的MAC地址
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    sprintf(mac_str, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("MAC: %s\n", mac_str);
    // 将MAC地址写入HTTP头数据
    xiaozhi_websocket.Device_id = mac_str;
    esp_http_client_set_header(client, "Device-Id", mac_str);
    // 获取UUID
    uint8_t custom_service_uuid[16];
    uuid128_from_mac(custom_service_uuid);
    /* static：xiaozhi_websocket.Client_id 会长期引用这块内存，
       放栈上函数返回后就悬空了（后续发起 WebSocket 会读到垃圾） */
    static char uuid_str[37];
    uuid128_to_str(custom_service_uuid, uuid_str);
    ESP_LOGI(TAG, "custom service uuid = %s", uuid_str);
    // 将UUID写入HTTP头数据
    xiaozhi_websocket.Client_id = uuid_str;
    esp_http_client_set_header(client, "Client-Id", uuid_str);
}
/* 用 STA MAC 做种子生成稳定的 128 位 UUID，字节 6/8 打上 RFC4122 版本/变体位 */
void uuid128_from_mac(uint8_t out[16])
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    uint32_t s = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) |
                 ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
    for (int i = 0; i < 16; i++)
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5; // xorshift32 扩散
        out[i] = (uint8_t)(s ^ mac[i % 6] ^ (uint8_t)(i * 0x9E));
    }
    out[6] = (out[6] & 0x0F) | 0x40; // version 4
    out[8] = (out[8] & 0x3F) | 0x80; // variant（RFC4122）;
}
void uuid128_to_str(const uint8_t u[16], char out[37]) // 37 = 36 字符 + '\0'
{
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}
// 写一个请求的结构体
void xiaozhi_active_request(void)
{
    // 创建JION结构体ROOT
    cJSON *root = cJSON_CreateObject();
    cJSON *application = cJSON_CreateObject();
    cJSON *board = cJSON_CreateObject();
    // 将application 和 device 加入root
    cJSON_AddItemToObject(root, "application", application);
    cJSON_AddItemToObject(root, "device", board);
    // 向application中添加数据
    cJSON_AddStringToObject(application, "version", "1.0.1");
    cJSON_AddStringToObject(application, "elf_sha256", esp_app_get_elf_sha256_str()); // 获取elf的hash值
    // 向device中添加数据
    cJSON_AddStringToObject(board, "type", "bread-compact-wifi");
    cJSON_AddStringToObject(board, "name", "bread-compact-wifi-128x64");

    /* 设备信息必须实时读取：写死的值会让日志和服务器记录全部失真，
       排查网络问题时会被带偏（之前 ip 写死 192.168.1.11 就是典型） */
    char ip_str[16] = "0.0.0.0";
    esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta_netif != NULL)
    {
        esp_netif_ip_info_t ip_info = {0};
        if (esp_netif_get_ip_info(sta_netif, &ip_info) == ESP_OK)
        {
            esp_ip4addr_ntoa(&ip_info.ip, ip_str, sizeof(ip_str));
        }
    }
    cJSON_AddStringToObject(board, "ip", ip_str);

    wifi_ap_record_t ap_info = {0};
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK)
    {
        cJSON_AddStringToObject(board, "ssid", (const char *)ap_info.ssid);
        cJSON_AddNumberToObject(board, "rssi", ap_info.rssi);
        cJSON_AddNumberToObject(board, "channel", ap_info.primary);
    }
    else
    {
        cJSON_AddStringToObject(board, "ssid", "unknown");
        cJSON_AddNumberToObject(board, "rssi", 0);
        cJSON_AddNumberToObject(board, "channel", 0);
    }

    cJSON_AddStringToObject(board, "mac", mac_str);
    // 转换JSON格式
    char *json = cJSON_PrintUnformatted(root);
    // 将结构体幅值给client
    esp_http_client_set_post_field(client, json, strlen(json));
    printf("JSON: %s\n", json); // 将转换后的格式打印出来
    // 释放结构体
    cJSON_Delete(root);
}
// 解析服务器传回的JJSON数据
void xiaozhi_active_parse(char *res, int len)
{
    // 获取JSON数据
    cJSON *root = cJSON_ParseWithLength(res, len);
    if (root == NULL)
    {
        ESP_LOGE(TAG, "cJSON_ParseWithLength failed");
        return;
    }
    // 获取websocket地址
    cJSON *websocket = cJSON_GetObjectItem(root, "websocket");
    if (websocket == NULL)
    {
        ESP_LOGE(TAG, "没有获取到WEBSOCKET数据");
        return;
    }
    // 获取websocket连接地址
    cJSON *websocket_url = cJSON_GetObjectItem(websocket, "url");
    if (websocket_url == NULL)
    {
        ESP_LOGE(TAG, "没有获取到WEBSOCKET连接地址");
        return;
    }
    char *str_websocket = cJSON_GetStringValue(websocket_url);          // 转换为字符串
    xiaozhi_websocket.websoket_url = malloc(strlen(str_websocket) + 1); // 开辟新的内存防止清除JSON后丢失数据
    strcpy(xiaozhi_websocket.websoket_url, str_websocket);              // 将原JSON中的数据拷贝到新的内存中
    // 获取websocket 密钥
    cJSON *str_websocket_token = cJSON_GetObjectItem(websocket, "token");
    if (str_websocket_token == NULL)
    {
        ESP_LOGE(TAG, "没有获取到WEBSOCKET密钥");
        return;
    }
    char *websocket_token = cJSON_GetStringValue(str_websocket_token);
    xiaozhi_websocket.websoket_token = malloc(strlen(websocket_token) + 1);
    strcpy(xiaozhi_websocket.websoket_token, websocket_token);
    // 获取activation
    cJSON *activation = cJSON_GetObjectItem(root, "activation");
    if (activation == NULL)
    {
        ESP_LOGE(TAG, "没有获取到activation说明已经被激活了");
        xiaozhi_websocket.active_flag = true; // 设置激活标志
        return;
    }
    else
    {
        // 有activation说明没有被激活
        cJSON *str_activation_code = cJSON_GetObjectItem(activation, "code"); // 获取activation中的code
        if (str_activation_code == NULL)
        {
            ESP_LOGE(TAG, "没有获取到activation中的code");
            xiaozhi_websocket.active_flag = false;
            return;
        }
        char code_buf[16];
        const char *activation_code;
        if (cJSON_IsString(str_activation_code))
        {
            activation_code = cJSON_GetStringValue(str_activation_code);
        }
        else
        {
            snprintf(code_buf, sizeof(code_buf), "%.0f", cJSON_GetNumberValue(str_activation_code));
            activation_code = code_buf;
        }
        xiaozhi_websocket.active_code = malloc(7);              // 申请7字符内存
        strcpy(xiaozhi_websocket.active_code, activation_code); // 拷贝数据
        ESP_LOGE(TAG, "soket连接的服务器为:%s 令牌为：%s 激活码为：%s",
                 xiaozhi_websocket.websoket_url,
                 xiaozhi_websocket.websoket_token,
                 xiaozhi_websocket.active_code);
    }
}