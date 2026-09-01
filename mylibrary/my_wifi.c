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

/* ------------------------------------------------------------------ */
/* WiFi 管理状态机（后台任务，不阻塞 app_main）                          */
/* ------------------------------------------------------------------ */

/* 配网模式下每隔多久尝试一次"用已保存配置重连"：路由器只是临时断了的话，
 * 设备能自动恢复，不需要用户重新配网 */
#define PORTAL_RECONNECT_MS  10000

typedef enum {
    WIFI_ST_CONNECT,   /* 用 NVS 保存的配置连接路由器 */
    WIFI_ST_MONITOR,   /* 已连上，正常运行；断线由事件回调自动重连 */
    WIFI_ST_PORTAL,    /* 重连失败/未配置：开 softAP + 配网页等用户 */
} wifi_state_t;

/**
 * @brief WiFi 后台管理任务：
 *        启动连一次已保存配置；之后全程监控断线。断线先自动重连
 *        MY_ESP_MAXIMUM_RETRY 次，耗尽才开热点配网；配网期间若路由器
 *        恢复（旧配置重连成功）会自动退出配网。用户提交新配置后用新配置重连。
 */
static void wifi_mgr_task(void *arg)
{
    wifi_hw_init();
    wifi_state_t st = WIFI_ST_CONNECT;

    while (true) {
        switch (st) {
        case WIFI_ST_CONNECT:
            /* wifi_init_sta() 阻塞直到成功或重连次数耗尽；
             * 没保存过配置也返回 ESP_FAIL，直接进配网 */
            if (wifi_init_sta() == ESP_OK) {
                ESP_LOGI(TAG, "connected to router, monitoring...");
                st = WIFI_ST_MONITOR;
            } else {
                st = WIFI_ST_PORTAL;
            }
            break;

        case WIFI_ST_MONITOR:
            /* 正常运行：这里阻塞等断线。断线后事件回调自动重连，
             * 重连次数耗尽才置 WIFI_FAIL_BIT，说明该进配网了 */
            xEventGroupClearBits(s_wifi_event_group, WIFI_FAIL_BIT);
            xEventGroupWaitBits(s_wifi_event_group, WIFI_FAIL_BIT,
                                pdTRUE, pdFALSE, portMAX_DELAY);
            ESP_LOGW(TAG, "reconnect exhausted, starting config portal");
            st = WIFI_ST_PORTAL;
            break;

        case WIFI_ST_PORTAL:
        {
            wifi_init_softap();
            if (portal_start() != ESP_OK) {
                ESP_LOGE(TAG, "portal start failed, retry in 5s");
                vTaskDelay(pdMS_TO_TICKS(5000));
                break;   /* 留在 PORTAL，稍后重试 */
            }
            ESP_LOGW(TAG, "config portal open: SSID=%s (http://192.168.4.1)",
                     MY_ESP_AP_SSID);

            bool recovered = false;
            while (true) {
                /* 等用户提交配置；超时则试着重连已保存配置
                 *（路由器可能只是临时断电，此时无需重新配网） */
                if (portal_wait_done_timeout(PORTAL_RECONNECT_MS)) {
                    ESP_LOGI(TAG, "portal config submitted, reconnecting");
                    break;
                }
                if (wifi_init_sta() == ESP_OK) {
                    ESP_LOGI(TAG, "router recovered, leaving portal");
                    recovered = true;
                    break;
                }
            }
            portal_stop();
            /* 已自动恢复 → 直接监控；用户重新配过 → 用新配置再连一次 */
            st = recovered ? WIFI_ST_MONITOR : WIFI_ST_CONNECT;
            break;
        }
        }
    }
}

/**
 * @brief WiFi 启动入口（放在 main 里调用）：
 *        NVS 初始化 + 启动后台 WiFi 管理任务后立即返回（非阻塞）。
 *        设备开机会直接进 UI，连接在后台进行；连不上会自动开热点配网。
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

    /* 连接逻辑全部移到后台任务：WIFI_Task 立即返回，app_main 继续初始化
     * NTP/天气/MQTT 等（它们都非阻塞、失败会自动重试，不依赖此刻已连上） */
    xTaskCreate(wifi_mgr_task, "wifi_mgr", 8192, NULL, 5, NULL);
}
