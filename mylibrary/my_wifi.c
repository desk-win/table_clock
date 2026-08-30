#include "my_wifi.h"

#include <string.h>

#include "config_portal.h"
#include "config_store.h"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1


static const char *TAG = "my_wifi";
static EventGroupHandle_t s_wifi_event_group;
static int s_retry_num = 0;
static bool s_wifi_started = false;   /* 记录 esp_wifi_start() 是否已调用，避免重复启动 */

/**
 * @brief 事件回调函数：
 *        WIFI_EVENT_STA_DISCONNECTED     —— STA 断开，自动重连，超过上限置 FAIL 位
 *        WIFI_EVENT_AP_STACONNECTED/...  —— 有设备连上/断开 softAP 热点
 *        IP_EVENT_STA_GOT_IP             —— 拿到 IP，置 CONNECTED 位
 *        注意：不再在 STA_START 里自动 connect，改为 wifi_connect_sta() 显式发起，
 *        避免"切模式后自动用旧配置连接"的竞态。
 */
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                          int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num < MY_ESP_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "retry to connect to the AP");
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGI(TAG,"connect to the AP fail");
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        /* softAP 模式下，有设备连上了热点 */
        wifi_event_ap_staconnected_t *event = (wifi_event_ap_staconnected_t *)event_data;
        ESP_LOGI(TAG, "station " MACSTR " join, AID=%d", MAC2STR(event->mac), event->aid);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *event = (wifi_event_ap_stadisconnected_t *)event_data;
        ESP_LOGI(TAG, "station " MACSTR " leave, AID=%d", MAC2STR(event->mac), event->aid);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

/* ------------------------------------------------------------------ */
/* 内部实现                                                             */
/* ------------------------------------------------------------------ */

/* WiFi 硬件 + 事件注册一次性初始化（可安全重复调用）。 */
static esp_err_t wifi_hw_init(void)
{
    static bool s_hw_inited = false;
    if (s_hw_inited) {
        return ESP_OK;
    }

    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    /* STA 与 AP 网口都提前创建：配网期间 STA+AP 双模式并行，热点一直可用 */
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    esp_err_t event_register;
    event_register = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &instance_any_id);
    ESP_ERROR_CHECK(event_register);
    event_register = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &instance_got_ip);
    ESP_ERROR_CHECK(event_register);

    s_hw_inited = true;
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

/**
 * @brief 用指定账号密码连接外部热点（STA）。
 *        全程保持 STA+AP 双模式，避免运行时切换模式导致"STA 自动用旧配置连接"的竞态；
 *        连接成功后关闭 softAP，只保留 STA。
 *        阻塞直到连接成功或重连次数用尽。
 */
esp_err_t wifi_connect_sta(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == '\0') {
        ESP_LOGW(TAG, "empty ssid, skip STA");
        return ESP_FAIL;
    }

    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    s_retry_num = 0;

    wifi_config_t wifi_config = { 0 };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    /* sae_h2e_identifier 为单字节数组（空标识符），{ 0 } 初始化已清零，无需赋值 */

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    if (!s_wifi_started) {
        ESP_ERROR_CHECK(esp_wifi_start());
        s_wifi_started = true;
    }

    esp_err_t ret = esp_wifi_connect();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(ret));
    }
    ESP_LOGI(TAG, "connecting to SSID:%s", ssid);

    /* 等待连接成功或重试次数用尽（FAIL 位） */
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY);

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected to ap SSID:%s", ssid);
        /* 连接成功：关掉配网热点，只留 STA */
        esp_wifi_set_mode(WIFI_MODE_STA);
        return ESP_OK;
    }
    ESP_LOGW(TAG, "Failed to connect to SSID:%s", ssid);
    return ESP_FAIL;
}

/**
 * @brief 用 NVS 里保存的账号密码连接外部热点。返回 ESP_OK 表示已连上。
 */
esp_err_t wifi_init_sta(void)
{
    char ssid[CONFIG_STORE_SSID_MAX + 1] = { 0 };
    char pass[CONFIG_STORE_PASS_MAX + 1] = { 0 };
    if (!config_store_get_wifi(ssid, sizeof(ssid), pass, sizeof(pass))) {
        ESP_LOGW(TAG, "no saved wifi config, skip STA");
        return ESP_FAIL;
    }
    return wifi_connect_sta(ssid, pass);
}

/**
 * @brief 开启 softAP 软热点模式，供手机连接后进行配网。
 *        前提：wifi_hw_init() 已调用。AP IP 为 192.168.4.1，DHCP 自动分配。
 */
esp_err_t wifi_init_softap(void)
{
    wifi_config_t wifi_config = {
        .ap = {
            .ssid = MY_ESP_AP_SSID,
            .password = MY_ESP_AP_PASS,
            .ssid_len = strlen(MY_ESP_AP_SSID),
            .channel = MY_ESP_AP_CHANNEL,
            .authmode = MY_ESP_AP_AUTHMODE,
            .max_connection = MY_ESP_AP_MAX_CONN,
        },
    };
    /* 密码为空时使用开放（OPEN）热点 */
    if (strlen(MY_ESP_AP_PASS) == 0) {
        wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    if (!s_wifi_started) {
        ESP_ERROR_CHECK(esp_wifi_start());
        s_wifi_started = true;
    }

    ESP_LOGI(TAG, "wifi_init_softap finished. SSID:%s, password:%s, channel:%d, max_conn:%d",
             MY_ESP_AP_SSID, MY_ESP_AP_PASS, MY_ESP_AP_CHANNEL, MY_ESP_AP_MAX_CONN);
    return ESP_OK;
}

/**
 * @brief WiFi 启动主流程（放在 main 里调用）：
 *        有保存的账号密码就先尝试连路由器；失败或未配置则开 softAP 配网门户，
 *        等用户在网页上配好 WiFi/时区后，用新配置重新连接。
 */
void WIFI_Task(void)
{
    //Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_ERROR_CHECK(nvs_flash_erase());
      ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    if (CONFIG_LOG_MAXIMUM_LEVEL > CONFIG_LOG_DEFAULT_LEVEL) {
        /* If you only want to open more logs in the wifi module, you need to make the max level greater than the default level,
         * and call esp_log_level_set() before esp_wifi_init() to improve the log level of the wifi module. */
        esp_log_level_set("wifi", CONFIG_LOG_MAXIMUM_LEVEL);
    }

    wifi_hw_init();

    /* 循环：连不上就开配网门户等用户配，配完回来重连 */
    while (true) {
        if (config_store_has_wifi() && wifi_init_sta() == ESP_OK) {
            break;   /* 已连上路由器 */
        }
        ESP_LOGW(TAG, "STA not connected, starting config portal");

        wifi_init_softap();
        if (portal_start() != ESP_OK) {
            ESP_LOGE(TAG, "portal start failed, retry in 5s");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        portal_wait_done();             /* 阻塞直到配网页提交 */
        vTaskDelay(pdMS_TO_TICKS(300)); /* 留时间给手机收"配置成功"响应 */
        portal_stop();
    }
    ESP_LOGI(TAG, "wifi connected to router, WIFI_Task done");
}
