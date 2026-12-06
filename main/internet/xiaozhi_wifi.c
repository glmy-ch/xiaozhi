#include "internet/xiaozhi_wifi.h"
#include "esp_heap_caps.h"
static EventGroupHandle_t s_wifi_event_group;
#define TAG "wifi station"
#define WIFI_CONNECTED_BIT BIT0
#define PROV_QR_VERSION "v1"
#define QRCODE_BASE_URL "https://espressif.github.io/esp-jumpstart/qrcode.html"
static int retries;
// 是否配过网
bool provisioned = false;
// 初始化WIFI_NVC
void xiaozhi_wifi_NVC_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
}
// 拼接设备地址
static void get_device_service_name(char *service_name, size_t max)
{
    uint8_t eth_mac[6];
    const char *ssid_prefix = "PROV_";
    esp_wifi_get_mac(WIFI_IF_STA, eth_mac);
    snprintf(service_name, max, "%s%02X%02X%02X",
             ssid_prefix, eth_mac[3], eth_mac[4], eth_mac[5]);
}
static void wifi_prov_print_qr(const char *name, const char *username, const char *pop, const char *transport)
{
    if (!name || !transport)
    {
        ESP_LOGW(TAG, "Cannot generate QR code payload. Data missing.");
        return;
    }
    char payload[150] = {0};
    if (pop)
    {
        snprintf(payload, sizeof(payload), "{\"ver\":\"%s\",\"name\":\"%s\""
                                           ",\"pop\":\"%s\",\"transport\":\"%s\"}",
                 PROV_QR_VERSION, name, pop, transport);
    }
    else
    {
        snprintf(payload, sizeof(payload), "{\"ver\":\"%s\",\"name\":\"%s\""
                                           ",\"transport\":\"%s\"}",
                 PROV_QR_VERSION, name, transport);
    }
    ESP_LOGI(TAG, "Scan this QR code from the provisioning application for Provisioning.");
    // esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    // esp_qrcode_generate(&cfg, payload);
    // 使用LVGL显示二维码
    xiaozhi_display_wifi_qrcode(payload, strlen(payload));
    ESP_LOGI(TAG, "If QR code is not visible, copy paste the below URL in a browser.\n%s?data=%s", QRCODE_BASE_URL, payload);
}

static void wifi_init_sta(void)
{
    /* Start Wi-Fi in station mode */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
}

// --------------------------------回调函数-----------------------------------------
static void event_handler(void *arg, esp_event_base_t event_base,
                          int32_t event_id, void *event_data)
{

    if (event_base == WIFI_EVENT)
    {
        if (event_id == WIFI_EVENT_STA_START)
        {
            // 可以成功进入Statino模式
            esp_wifi_connect();
            ESP_LOGI(TAG, "wifi_init_sta finished.");
        }
        if (event_id == WIFI_EVENT_STA_DISCONNECTED)
        {
            // 可以成功进入Statino模式
            esp_wifi_connect();
            ESP_LOGI(TAG, "wifi_init_sta finished.");
        }
    }
    if (event_base == IP_EVENT)
    {
        if (event_id == IP_EVENT_STA_GOT_IP)
        {
            // 成功获取IP
            xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
            ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
            ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
            ESP_LOGI(TAG, "woc! 成功连接上WIFI了\n");

            /* 打印网关与 DNS：HTTPS 的第一步是域名解析，
               DHCP 没下发 DNS 时会直接报 "getaddrinfo() returns ..."，连接根本发不出去 */
            ESP_LOGI(TAG, "netmask:" IPSTR " gw:" IPSTR,
                     IP2STR(&event->ip_info.netmask), IP2STR(&event->ip_info.gw));

            esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (netif != NULL)
            {
                esp_netif_dns_info_t dns = {0};
                if (esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK)
                {
                    ESP_LOGI(TAG, "DNS: " IPSTR, IP2STR(&dns.ip.u_addr.ip4));
                }

                /* 主 DNS 为空：直接顶上 */
                if (dns.ip.u_addr.ip4.addr == 0)
                {
                    esp_netif_dns_info_t main_dns = {0};
                    main_dns.ip.type = ESP_IPADDR_TYPE_V4;
                    main_dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(223, 5, 5, 5);
                    esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &main_dns);
                    ESP_LOGW(TAG, "DHCP 未下发 DNS，主 DNS 已设为 223.5.5.5");
                }

                /* 无论主 DNS 是什么都挂一个公共 DNS 备用：
                   Windows 移动热点(ICS) 与部分公共 WiFi 的主 DNS 常常不转发查询，
                   表现为 getaddrinfo 返回空，但网关明明是通的 */
                esp_netif_dns_info_t backup_dns = {0};
                backup_dns.ip.type = ESP_IPADDR_TYPE_V4;
                backup_dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(223, 5, 5, 5);
                if (esp_netif_set_dns_info(netif, ESP_NETIF_DNS_BACKUP, &backup_dns) == ESP_OK)
                {
                    ESP_LOGI(TAG, "备用 DNS: 223.5.5.5");
                }
            }

            // 联网成功：清掉配网二维码（IP 已在上面日志里打印）
            xiaozhi_display_wifi_qrcode_clear();
        }
    }
    if (event_base == WIFI_PROV_EVENT)
    {
        switch (event_id)
        { // 打印日志不做作任何处理
        case WIFI_PROV_START:
            ESP_LOGI(TAG, "Provisioning started");
            break;
        case WIFI_PROV_CRED_RECV:
        { // 获取WIFI信息
            wifi_sta_config_t *wifi_sta_cfg = (wifi_sta_config_t *)event_data;
            ESP_LOGI(TAG, "Received Wi-Fi credentials"
                          "\n\tSSID     : %s\n\tPassword : %s",
                     (const char *)wifi_sta_cfg->ssid,
                     (const char *)wifi_sta_cfg->password);
            break;
        }
        case WIFI_PROV_CRED_FAIL:
        { // WIFI信息错误 打印失败的原因，然后把配网管理器的状态重置
            wifi_prov_sta_fail_reason_t *reason = (wifi_prov_sta_fail_reason_t *)event_data;
            ESP_LOGE(TAG, "Provisioning failed!\n\tReason : %s"
                          "\n\tPlease reset to factory and retry provisioning",
                     (*reason == WIFI_PROV_STA_AUTH_ERROR) ? "Wi-Fi station authentication failed" : "Wi-Fi access-point not found");
            retries++;
            if (retries >= 5)
            {
                ESP_LOGI(TAG, "Failed to connect with provisioned AP, resetting provisioned credentials");
                wifi_prov_mgr_reset_sm_state_on_failure();
                retries = 0;
            }
            break;
        }
        case WIFI_PROV_CRED_SUCCESS:
            ESP_LOGI(TAG, "Provisioning successful");
#ifdef CONFIG_EXAMPLE_RESET_PROV_MGR_ON_FAILURE
            retries = 0;
#endif
            break;
        case WIFI_PROV_END:
            /* De-initialize manager once provisioning is finished */
            wifi_prov_mgr_deinit();
            // 配网结束：二维码已经没用了，清掉
            xiaozhi_display_wifi_qrcode_clear();
            break;
        default:
            break;
        }
    }
    if (event_base == PROTOCOMM_TRANSPORT_BLE_EVENT)
    {
        switch (event_id)
        {
        case PROTOCOMM_TRANSPORT_BLE_CONNECTED:
            ESP_LOGI(TAG, "BLE transport: Connected!");
            break;
        case PROTOCOMM_TRANSPORT_BLE_DISCONNECTED:
            ESP_LOGI(TAG, "BLE transport: Disconnected!");
            break;
        default:
            break;
        }
    }
    if (event_base == PROTOCOMM_SECURITY_SESSION_EVENT)
    {
        switch (event_id)
        {
        case PROTOCOMM_SECURITY_SESSION_SETUP_OK:
            ESP_LOGI(TAG, "Secured session established!");
            break;
        case PROTOCOMM_SECURITY_SESSION_INVALID_SECURITY_PARAMS:
            ESP_LOGE(TAG, "Received invalid security parameters for establishing secure session!");
            break;
        case PROTOCOMM_SECURITY_SESSION_CREDENTIALS_MISMATCH:
            ESP_LOGE(TAG, "Received incorrect username and/or PoP for establishing secure session!");
            break;
        default:
            break;
        }
    }
}
// 初始化WIFI
void xiaozhi_wifi_init(void)
{
    // 初始化NVC
    xiaozhi_wifi_NVC_init();
    // 创建事件组
    s_wifi_event_group = xEventGroupCreate();
    // 初始化netif
    ESP_ERROR_CHECK(esp_netif_init());
    // 初始化事件组
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    esp_event_handler_instance_t instance_wifi_prov_event;
    esp_event_handler_instance_t instance_proto_transport_ble_event;
    esp_event_handler_instance_t instance_proto_transport_event;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));
    // 注册使用蓝牙配置WIFI的回调函数
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_PROV_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_wifi_prov_event));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(PROTOCOMM_TRANSPORT_BLE_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_proto_transport_ble_event));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(PROTOCOMM_SECURITY_SESSION_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_proto_transport_event));
    wifi_prov_mgr_config_t config = {
        .scheme = wifi_prov_scheme_ble,
        .scheme_event_handler = WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM,
    };
    // 初始化wifi provisioning
    ESP_ERROR_CHECK(wifi_prov_mgr_init(config));
    // 布尔值,用来判断有没有配置过网
    provisioned = false;
    // 判断是否配置过网
    ESP_ERROR_CHECK(wifi_prov_mgr_is_provisioned(&provisioned));
    // 如果没有配置过网
    if (!provisioned)
    {
        ESP_LOGI(TAG, "Starting provisioning");
        // 获取服务名
        char service_name[12];
        get_device_service_name(service_name, sizeof(service_name));
        // 设置加密协议
        wifi_prov_security_t security = WIFI_PROV_SECURITY_1;
        // 获取pop
        const char *pop = "abcd1234";
        wifi_prov_security1_params_t *sec_params = pop;
        const char *service_key = NULL;
        const char *username = NULL;
        // 创建UUID
        uint8_t custom_service_uuid[] = {
            /* LSB <---------------------------------------
             * ---------------------------------------> MSB */
            0xb4,
            0xdf,
            0x5a,
            0x1c,
            0x3f,
            0x6b,
            0xf4,
            0xbf,
            0xea,
            0x4a,
            0x82,
            0x03,
            0x04,
            0x90,
            0x1a,
            0x02,
        };
        // 设置UUID
        wifi_prov_scheme_ble_set_service_uuid(custom_service_uuid);
        wifi_prov_mgr_endpoint_create("custom-data");

        // 配网启动前先看一下内部 RAM 还剩多少（FreeRTOS/蓝牙/Wi-Fi 只能用内部 RAM）
        ESP_LOGI(TAG, "[heap] before prov start: free=%u internal=%u dma=%u",
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));

        ESP_ERROR_CHECK(wifi_prov_mgr_start_provisioning(security, (const void *)sec_params, service_name,
                                                         service_key));

        ESP_LOGI(TAG, "[heap] after prov start: free=%u internal=%u dma=%u",
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));

        wifi_prov_print_qr(service_name, username, pop, "ble");
    }
    else
    {
        ESP_LOGI(TAG, "Already provisioned, starting Wi-Fi STA");
        wifi_prov_mgr_deinit();
        wifi_init_sta();
    }
    ESP_LOGI(TAG, "wifi_init_sta finished.");
}

// 需要时再等待联网成功，别在 init 里死等，否则 LCD 预览永远起不来
bool xiaozhi_wifi_wait_connected(uint32_t timeout_ms)
{
    if (s_wifi_event_group == NULL)
    {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT,
                                           pdFALSE,
                                           pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_CONNECTED_BIT) != 0;
}

void xiaozhi_wifi_reset(void)
{
    esp_wifi_restore();
    // 重启esp32单片机
    esp_restart();
}