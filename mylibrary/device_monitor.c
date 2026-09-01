#include <string.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_task.h"
#include "lwip/ip_addr.h"
#include "apps/ping/ping_sock.h"
#include "device_monitor.h"

static const char *TAG = "device_monitor";

/* ============================================================================
 * 设备配置表：在这里增删/修改被监控的设备（电脑 / 手机 / 路由器……）。
 *
 * 判定"在线" = ICMP ping 收到回包。因此：
 *   - 路由器 / Linux / 手机（亮屏联网时）：默认都回 ICMP，直接填 IP 即可；
 *   - Windows 电脑：默认防火墙屏蔽 ICMP 回显，会误判离线，需在防火墙
 *     "入站规则"放行"回显请求 (ICMPv4-In)"，或改用 TCP 探测。
 * ==========================================================================*/
static device_t s_devices[] = {
    { .name = "路由器", .host = "192.168.1.1",   .interval_s = 10, .timeout_ms = 1000, .fail_threshold = 2, .enabled = true },
    { .name = "电脑",   .host = "192.168.94.208", .interval_s = 10, .timeout_ms = 1000, .fail_threshold = 2, .enabled = true },
    { .name = "手机",   .host = "192.168.94.45", .interval_s = 15, .timeout_ms = 1000, .fail_threshold = 3, .enabled = true },
};
#define DEVICE_COUNT  (sizeof(s_devices) / sizeof(s_devices[0]))

device_state device_st;

/* probe_ping() 返回码：>=0 表示在线，值为 RTT(ms)；负数为失败原因 */
enum {
    PROBE_TIMEOUT = -1,  /* 无回包（主机离线 / Windows 防火墙屏蔽 ICMP） */
    PROBE_ERROR   = -2,  /* 域名解析失败 / ping 会话创建失败 */
};

static SemaphoreHandle_t s_mutex;

/* ------------------------------------------------------------------ */
/* ICMP ping 探测（esp_ping：lwIP 自带的 ICMP 回显，内部有独立任务）      */
/* ------------------------------------------------------------------ */

/* on_ping_end 回调参数 */
typedef struct {
    SemaphoreHandle_t done;    /* 整个 ping 序列结束后置位 */
    bool              success; /* 是否收到过回包 */
    int32_t           rtt_ms;  /* 往返时延 */
} ping_result_t;

/* ping 会话结束回调（由 esp_ping 内部任务调用） */
static void ping_end_cb(esp_ping_handle_t hdl, void *args)
{
    ping_result_t *r = (ping_result_t *)args;
    uint32_t received = 0, rtt = 0;
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY,   &received, sizeof(received));
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &rtt,      sizeof(rtt));
    r->success = (received > 0);
    r->rtt_ms  = r->success ? (int32_t)rtt : -1;
    xSemaphoreGive(r->done);
}

/* 域名/IP → ip_addr_t（先按 IPv4 点分十进制，失败再走 lwIP DNS） */
static bool host_to_ipaddr(const char *host, ip_addr_t *out)
{
    ip4_addr_t ip4;
    if (ip4addr_aton(host, &ip4)) {
        out->type = IPADDR_TYPE_V4;
        out->u_addr.ip4 = ip4;
        return true;
    }
    /* 域名：lwIP getaddrinfo（阻塞式，解析失败返回 NULL） */
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || res == NULL) {
        return false;
    }
    struct sockaddr_in *sa = (struct sockaddr_in *)res->ai_addr;
    out->type = IPADDR_TYPE_V4;
    out->u_addr.ip4.addr = sa->sin_addr.s_addr;
    freeaddrinfo(res);
    return true;
}

/* 对 host 发 1 次 ICMP 回显：返回 RTT(ms)（>=0 在线）或负错误码 */
static int probe_ping(const char *host, uint32_t timeout_ms)
{
    ip_addr_t target;
    if (!host_to_ipaddr(host, &target)) {
        ESP_LOGE(TAG, "%s 解析失败", host);
        return PROBE_ERROR;
    }

    ping_result_t res = {
        .done    = xSemaphoreCreateBinary(),
        .success = false,
        .rtt_ms  = -1,
    };
    if (res.done == NULL) {
        return PROBE_ERROR;
    }

    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.count       = 1;            /* 只发 1 个包，最坏 timeout_ms 内结束 */
    cfg.interval_ms = timeout_ms;
    cfg.timeout_ms  = timeout_ms;   /* 单包等待回包超时 */
    cfg.data_size   = 32;
    cfg.target_addr = target;

    esp_ping_callbacks_t cbs = {
        .cb_args     = &res,
        .on_ping_end = ping_end_cb,
    };

    esp_ping_handle_t ping = NULL;
    if (esp_ping_new_session(&cfg, &cbs, &ping) != ESP_OK) {
        vSemaphoreDelete(res.done);
        ESP_LOGE(TAG, "%s esp_ping_new_session 失败", host);
        return PROBE_ERROR;
    }
    if (esp_ping_start(ping) != ESP_OK) {
        vSemaphoreDelete(res.done);
        esp_ping_delete_session(ping);
        ESP_LOGE(TAG, "%s esp_ping_start 失败", host);
        return PROBE_ERROR;
    }

    /* 阻塞等 on_ping_end（count=1，最坏 timeout_ms 内必回调，多留 2s 余量） */
    bool ended = xSemaphoreTake(res.done, pdMS_TO_TICKS(timeout_ms + 2000)) == pdTRUE;

    esp_ping_stop(ping);
    esp_ping_delete_session(ping);
    vSemaphoreDelete(res.done);

    if (!ended) {
        return PROBE_TIMEOUT;   /* 内部任务异常，按离线处理 */
    }
    return res.success ? res.rtt_ms : PROBE_TIMEOUT;
}

/* ------------------------------------------------------------------ */
/* 状态更新：防抖 + 状态变更日志                                         */
/* ------------------------------------------------------------------ */
static void update_device(device_t *d, int result)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);

    if (result >= 0) {                    /* 在线 */
        d->success_count++;
        d->last_latency_ms = result;
        if (!d->online) {                 /* 刚上线，打日志 */
            d->online = true;
            d->fail_count = 0;
            ESP_LOGI(TAG, "[%s] %s 上线 ✓  RTT %d ms", d->name, d->host, result);
        }
    } else {                              /* 失败 */
        d->fail_count++;
        d->last_latency_ms = -1;
        if (d->online && d->fail_count >= d->fail_threshold) {
            d->online = false;            /* 连续失败达阈值才转离线（防抖） */
            ESP_LOGW(TAG, "[%s] %s 离线 ✗（连续 %u 次失败）",d->name, d->host, (unsigned)d->fail_count);
        } else if (d->online) {
            ESP_LOGD(TAG, "[%s] %s 探测失败 %u/%u",
                     d->name, d->host, (unsigned)d->fail_count, (unsigned)d->fail_threshold);
        }
    }

    xSemaphoreGive(s_mutex);
}

/* ------------------------------------------------------------------ */
/* 探测任务                                                             */
/* ------------------------------------------------------------------ */
static bool wifi_ready(void)
{
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (nif == NULL) {
        return false;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(nif, &ip) != ESP_OK) {
        return false;
    }
    return ip.ip.addr != 0;
}

static void device_monitor_task(void *arg)
{
    ESP_LOGI(TAG, "设备监控启动（ICMP ping），共 %d 台", DEVICE_COUNT);
    for (int i = 0; i < DEVICE_COUNT; i++) {
        ESP_LOGI(TAG, "  [%d] %-8s %s 周期%us 超时%ums%s",
                 i, s_devices[i].name, s_devices[i].host,
                 (unsigned)s_devices[i].interval_s, (unsigned)s_devices[i].timeout_ms,
                 s_devices[i].enabled ? "" : "（已禁用）");
    }

    /* 等 STA 拿到 IP 再开始探测 */
    while (!wifi_ready()) {
        ESP_LOGD(TAG, "等待 STA 连接...");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "STA 已就绪，开始探测");

    uint32_t last_summary_s = 0;
    for (;;) {
        for (int i = 0; i < DEVICE_COUNT; i++) {
            device_t *d = &s_devices[i];
            if (!d->enabled) {
                continue;
            }

            uint32_t now_s = esp_timer_get_time() / 1000000;
            if (now_s - d->last_probe_s >= d->interval_s) {
                int r = probe_ping(d->host, d->timeout_ms);
                update_device(d, r);
                d->last_probe_s = now_s;
            }
        }

        uint32_t now_s = esp_timer_get_time() / 1000000;
        
        if (now_s - last_summary_s >= 5) {
            last_summary_s = now_s;
            for (int i = 0; i < DEVICE_COUNT; i++) {
                device_t *d = &s_devices[i];
                if (!d->enabled) {
                    continue;
                }
                /* 映射到 device_st 字段：下标必须与 s_devices[] 顺序一致
                 * （0=路由器 1=电脑 2=手机）。曾写成 case 1/2/3 导致路由器
                 * 状态匹配不到，后又错位成 0/1/2，三种状态整体串位。 */
                bool online = d->online;
                switch(i){
                    case 0: device_st.router_state  = online; break;
                    case 1: device_st.computer_state = online; break;
                    case 2: device_st.phone_state    = online; break;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(500));   /* 调度粒度 500ms，最短间隔 ±0.5s */
    }
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */
void device_monitor_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) {
        ESP_LOGE(TAG, "互斥锁创建失败");
        return;
    }
    ESP_LOGI(TAG, "device_monitor_init");
    xTaskCreate(device_monitor_task, "device_monitor", 4096, NULL, 5, NULL);
}

int device_monitor_count(void)
{
    return DEVICE_COUNT;
}

bool device_monitor_get(int idx, device_t *out)
{
    if (out == NULL || idx < 0 || idx >= DEVICE_COUNT) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_devices[idx];
    xSemaphoreGive(s_mutex);
    return true;
}
