#include "config_portal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "config_store.h"
#include "dns_server.h"

static const char *TAG = "config_portal";

static httpd_handle_t s_server = NULL;
static dns_server_handle_t s_dns = NULL;
/* 配网完成信号：POST handler 里保存配置后置位，portal_wait_done() 里等待 */
static SemaphoreHandle_t s_config_done = NULL;

static void portal_notify_done(void);   /* POST handler 前置声明 */

/* ------------------------------------------------------------------ */
/* 配网页（中文，手机自适应）                                           */
/* ------------------------------------------------------------------ */

static const char PORTAL_PAGE_HTML[] =
    "<!DOCTYPE html>"
    "<html lang=\"zh-CN\">"
    "<head>"
    "<meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>设备配网</title>"
    "<style>"
    "*{box-sizing:border-box}"
    "body{font-family:-apple-system,'PingFang SC','Microsoft YaHei',sans-serif;"
    "max-width:420px;margin:0 auto;padding:32px 20px;color:#333;background:#f5f6f7}"
    "h1{text-align:center;font-size:22px;margin-bottom:4px}"
    ".sub{text-align:center;color:#888;font-size:13px;margin-bottom:28px}"
    ".card{background:#fff;border-radius:12px;padding:24px;box-shadow:0 2px 8px rgba(0,0,0,.06)}"
    ".form-group{margin-bottom:18px}"
    "label{display:block;font-size:14px;font-weight:600;margin-bottom:6px}"
    "input,select{width:100%;height:44px;padding:0 12px;font-size:16px;"
    "border:1px solid #ddd;border-radius:8px;outline:none}"
    "input:focus,select:focus{border-color:#2d8cf0}"
    "button{width:100%;height:48px;margin-top:6px;font-size:17px;color:#fff;"
    "background:#2d8cf0;border:none;border-radius:8px;cursor:pointer}"
    "button:active{opacity:.85}"
    ".tip{font-size:12px;color:#999;margin-top:14px;text-align:center}"
    "</style>"
    "</head>"
    "<body>"
    "<h1>设备配网</h1>"
    "<p class=\"sub\">选择 WiFi 并输入密码，配置成功后设备将自动连接</p>"
    "<div class=\"card\">"
    "<form method=\"POST\" action=\"/\">"
    "<div class=\"form-group\"><label>WiFi 名称</label>"
    "<input type=\"text\" name=\"ssid\" required maxlength=\"32\" placeholder=\"请输入 WiFi 名称\"></div>"
    "<div class=\"form-group\"><label>WiFi 密码</label>"
    "<input type=\"password\" name=\"password\" maxlength=\"63\" placeholder=\"请输入 WiFi 密码\"></div>"
    "<div class=\"form-group\"><label>时区</label>"
    "<select name=\"tz\">"
    "<option value=\"CST-8\" selected>中国标准时间 (UTC+8)</option>"
    "<option value=\"JST-9\">日本 (UTC+9)</option>"
    "<option value=\"KST-9\">韩国 (UTC+9)</option>"
    "<option value=\"SGT-8\">新加坡 (UTC+8)</option>"
    "<option value=\"ICT-7\">泰国/越南 (UTC+7)</option>"
    "<option value=\"IST-5:30\">印度 (UTC+5:30)</option>"
    "<option value=\"GMT0BST-1\">英国伦敦 (UTC+0)</option>"
    "<option value=\"CET-1CEST-2\">中欧 (UTC+1)</option>"
    "<option value=\"EST5EDT\">美国东部 (UTC-5)</option>"
    "<option value=\"CST6CDT\">美国中部 (UTC-6)</option>"
    "<option value=\"PST8PDT\">美国西部 (UTC-8)</option>"
    "</select></div>"
    "<button type=\"submit\">保存并连接</button>"
    "</form>"
    "<p class=\"tip\">配置成功后，本热点将关闭并自动连接所选 WiFi</p>"
    "</div>"
    "</body>"
    "</html>";

static const char SUCCESS_PAGE_HTML[] =
    "<!DOCTYPE html>"
    "<html lang=\"zh-CN\">"
    "<head><meta charset=\"UTF-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
    "<title>配置成功</title>"
    "<style>"
    "body{font-family:-apple-system,'PingFang SC','Microsoft YaHei',sans-serif;"
    "max-width:420px;margin:0 auto;padding:60px 20px;text-align:center;color:#333;background:#f5f6f7}"
    ".ok{width:64px;height:64px;line-height:64px;border-radius:50%;background:#52c41a;"
    "color:#fff;font-size:34px;margin:0 auto 20px}"
    "h1{font-size:22px;margin-bottom:8px}"
    "p{color:#888;font-size:14px;line-height:1.6}"
    "</style></head>"
    "<body>"
    "<div class=\"ok\">&#10003;</div>"
    "<h1>配置成功</h1>"
    "<p>设备正在连接所选 WiFi&#8230;<br>本热点即将关闭，页面会断开连接，属正常现象。</p>"
    "</body>"
    "</html>";

/* ------------------------------------------------------------------ */
/* 表单解析（application/x-www-form-urlencoded）                       */
/* ------------------------------------------------------------------ */

/* URL 解码：%XX 转成字符，'+' 转成空格 */
static void url_decode(char *dst, const char *src, size_t dst_size)
{
    size_t i = 0, j = 0;
    while (src[i] != '\0' && j + 1 < dst_size) {
        if (src[i] == '%' && isxdigit((unsigned char)src[i + 1]) &&
            isxdigit((unsigned char)src[i + 2])) {
            char hex[3] = { src[i + 1], src[i + 2], '\0' };
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 3;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            i++;
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

/* 按 & 拆分字段，取出 name=value 中的 value（自动 URL 解码）。
 * 返回 false 表示字段不存在或为空。 */
static bool form_get_field(const char *body, const char *name, char *out, size_t out_size)
{
    const size_t name_len = strlen(name);
    const char *p = body;

    while (*p != '\0') {
        const char *amp = strchr(p, '&');
        const size_t pair_len = amp ? (size_t)(amp - p) : strlen(p);

        if (pair_len > name_len && strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
            const char *val = p + name_len + 1;
            size_t val_len = pair_len - name_len - 1;
            char tmp[256];
            if (val_len >= sizeof(tmp)) {
                val_len = sizeof(tmp) - 1;
            }
            memcpy(tmp, val, val_len);
            tmp[val_len] = '\0';
            url_decode(out, tmp, out_size);
            return out[0] != '\0';
        }
        p = amp ? amp + 1 : p + strlen(p);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* HTTP 处理器                                                         */
/* ------------------------------------------------------------------ */

/* GET / ：返回配网页 */
static esp_err_t root_get_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "serve config page");
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, PORTAL_PAGE_HTML, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* POST / ：接收表单，保存 WiFi + 时区，通知配网完成 */
static esp_err_t root_post_handler(httpd_req_t *req)
{
    char body[512];
    int remaining = req->content_len;
    if (remaining <= 0 || remaining >= (int)sizeof(body)) {
        ESP_LOGW(TAG, "invalid content_len=%d", req->content_len);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid content length");
        return ESP_FAIL;
    }

    /* 循环读到完整 body（小表单，512B 足够） */
    int received = 0;
    while (remaining > 0) {
        int ret = httpd_req_recv(req, body + received, remaining);
        if (ret <= 0) {
            if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;   /* 读超时重试 */
            }
            ESP_LOGW(TAG, "recv failed: %d", ret);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "read body failed");
            return ESP_FAIL;
        }
        received += ret;
        remaining -= ret;
    }
    body[received] = '\0';

    char ssid[CONFIG_STORE_SSID_MAX + 1] = { 0 };
    char pass[CONFIG_STORE_PASS_MAX + 1] = { 0 };
    char tz[CONFIG_STORE_TZ_MAX + 1] = { 0 };

    if (!form_get_field(body, "ssid", ssid, sizeof(ssid)) ||
        !form_get_field(body, "password", pass, sizeof(pass))) {
        ESP_LOGW(TAG, "missing ssid/password field");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ssid/password");
        return ESP_FAIL;
    }
    if (!form_get_field(body, "tz", tz, sizeof(tz))) {
        strncpy(tz, "CST-8", sizeof(tz) - 1);
        tz[sizeof(tz) - 1] = '\0';
    }

    ESP_LOGI(TAG, "config received: ssid=%s, tz=%s", ssid, tz);

    config_store_set_wifi(ssid, pass);
    config_store_set_tz(tz);

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, SUCCESS_PAGE_HTML, HTTPD_RESP_USE_STRLEN);

    portal_notify_done();
    return ESP_OK;
}

/* 404 → 302 重定向到配网页：手机访问任意网址都会跳到这里（捕获门户关键） */
static esp_err_t http_404_error_handler(httpd_req_t *req, httpd_err_code_t err)
{
    httpd_resp_set_status(req, "302 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", "/");
    /* iOS 需要响应体才能识别捕获门户，不能只 302 */
    httpd_resp_send(req, "Redirect to the config portal", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

static void portal_notify_done(void)
{
    if (s_config_done != NULL) {
        xSemaphoreGive(s_config_done);
    }
}

esp_err_t portal_start(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }

    /* 捕获门户会让手机发送大量探测请求（未知 URI），压低 httpd 日志避免刷屏 */
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    s_config_done = xSemaphoreCreateBinary();
    if (s_config_done == NULL) {
        return ESP_ERR_NO_MEM;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_open_sockets = 13;
    cfg.lru_purge_enable = true;   /* 手机探测域名会制造大量无效请求，允许淘汰空闲连接 */
    if (httpd_start(&s_server, &cfg) != ESP_OK) {
        vSemaphoreDelete(s_config_done);
        s_config_done = NULL;
        return ESP_FAIL;
    }

    static const httpd_uri_t uri_root_get = {
        .uri = "/", .method = HTTP_GET, .handler = root_get_handler
    };
    static const httpd_uri_t uri_root_post = {
        .uri = "/", .method = HTTP_POST, .handler = root_post_handler
    };
    httpd_register_uri_handler(s_server, &uri_root_get);
    httpd_register_uri_handler(s_server, &uri_root_post);
    httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND, http_404_error_handler);

    /* 捕获门户 DNS：所有 A 查询都应答为 softAP 的 IP */
    dns_server_config_t dns_cfg = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    s_dns = start_dns_server(&dns_cfg);

    ESP_LOGI(TAG, "portal started: http://192.168.4.1/");
    return ESP_OK;
}

void portal_wait_done(void)
{
    if (s_config_done != NULL) {
        xSemaphoreTake(s_config_done, portMAX_DELAY);
    }
}

bool portal_wait_done_timeout(uint32_t timeout_ms)
{
    if (s_config_done == NULL) {
        return false;
    }
    return xSemaphoreTake(s_config_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void portal_stop(void)
{
    if (s_dns != NULL) {
        stop_dns_server(s_dns);
        s_dns = NULL;
    }
    if (s_server != NULL) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    if (s_config_done != NULL) {
        vSemaphoreDelete(s_config_done);
        s_config_done = NULL;
    }
    ESP_LOGI(TAG, "portal stopped");
}
