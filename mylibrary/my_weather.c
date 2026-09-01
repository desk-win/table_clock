#include "my_weather.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "lvgl.h"

static const char *TAG = "my_weather";

/* 中文字体（14px，只包含本项目用到的汉字，见 fonts/lv_font_cn_14.c）。
 * 生成方式：lvgl.io/tools/fontconverter / lv_font_conv，SimHei.ttf 子集。 */
LV_FONT_DECLARE(lv_font_cn_14);

/* 心知天气 API 私钥与查询地点。
 * location 支持两种格式，此处用经纬度小数（北纬23°06'32" 东经113°15'53"
 * => 23.108889:113.264722）。城市拼音（如 "beijing"）同样有效。 */
#define WEATHER_API_KEY       "SKQkOn7lBoqRd00dR"
#define WEATHER_LOCATION      "23.108889:113.264722"

/* 自动刷新周期：30 分钟。间隔期间用上次缓存数据，不发网络请求。 */
#define WEATHER_REFRESH_MS    (30 * 60 * 1000)
/* 获取失败后的重试间隔（WiFi 闪断等场景能较快恢复，成功后再回到 30 分钟周期） */
#define WEATHER_RETRY_MS      30000

#define WEATHER_HTTP_TIMEOUT_MS  10000
#define WEATHER_RESP_BUF_SIZE    1024

/* 最近一次成功获取的天气数据 + 是否有效。
 * humidity 初始为 -1（未知）：daily 接口拿不到湿度时显示 "--" 而非 "湿度0%" */
static weather_data_t s_weather = { .humidity = -1 };
static volatile bool s_has_data = false;

/* HTTP 响应体收集缓冲 */
typedef struct {
    char   *buf;
    size_t  len;
    size_t  capacity;
} resp_buf_t;

/* HTTP 事件回调：只做一件事，把响应体累积到 resp_buf_t 里 */
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA) {
        resp_buf_t *rb = (resp_buf_t *)evt->user_data;
        if (rb->len + evt->data_len < rb->capacity) {
            memcpy(rb->buf + rb->len, evt->data, evt->data_len);
            rb->len += evt->data_len;
            rb->buf[rb->len] = '\0';
        }
    }
    return ESP_OK;
}

/* HTTP GET，成功且响应非空则把响应体写入 out，返回 true */
static bool http_get_body(const char *url, char *out, size_t cap)
{
    resp_buf_t rb = { .buf = out, .len = 0, .capacity = cap };
    out[0] = '\0';

    esp_http_client_config_t cfg = {
        .url              = url,
        .event_handler    = http_event_handler,
        .user_data        = &rb,
        .timeout_ms       = WEATHER_HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,   /* 系统证书包校验证书 */
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        ESP_LOGE(TAG, "HTTP client init failed");
        return false;
    }

    esp_err_t err = esp_http_client_perform(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || rb.len == 0) {
        ESP_LOGW(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

/* 解析 v3/weather/now.json（当前实况）。
 * 响应结构：{"results":[{"now":{"text":"多云","code":"4","temperature":"24", ...}}]}
 * 注意：now 接口不保证返回 humidity / feels_like，这两项按可选处理。 */
static bool weather_parse_now(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        ESP_LOGW(TAG, "JSON parse failed");
        return false;
    }

    cJSON *results = cJSON_GetObjectItem(root, "results");
    cJSON *first   = (results && cJSON_IsArray(results)) ? cJSON_GetArrayItem(results, 0) : NULL;
    cJSON *now     = first ? cJSON_GetObjectItem(first, "now") : NULL;
    if (now == NULL) {
        ESP_LOGW(TAG, "Unexpected response format");
        cJSON_Delete(root);
        return false;
    }

    cJSON *text        = cJSON_GetObjectItem(now, "text");
    cJSON *temperature = cJSON_GetObjectItem(now, "temperature");
    cJSON *feels_like  = cJSON_GetObjectItem(now, "feels_like");

    if (!cJSON_IsString(text) || !cJSON_IsString(temperature)) {
        ESP_LOGW(TAG, "Missing fields in response");
        cJSON_Delete(root);
        return false;
    }

    snprintf(s_weather.text, sizeof(s_weather.text), "%s", text->valuestring);
    s_weather.temperature = atoi(temperature->valuestring);
    s_weather.feels_like  = cJSON_IsString(feels_like) ? atoi(feels_like->valuestring)
                                                       : s_weather.temperature;

    cJSON_Delete(root);
    return true;
}

/* 解析 v3/weather/daily.json（每日预报），取今天的湿度。
 * 响应结构：{"results":[{"daily":[{"date":"...","humidity":"75", ...}, ...]}]}
 * 湿度为当日平均值（免费套餐下 now 接口不返回湿度，只能用这里的数据）。 */
static void weather_parse_daily(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        return;
    }

    cJSON *results = cJSON_GetObjectItem(root, "results");
    cJSON *first   = (results && cJSON_IsArray(results)) ? cJSON_GetArrayItem(results, 0) : NULL;
    cJSON *daily   = first ? cJSON_GetObjectItem(first, "daily") : NULL;
    cJSON *today   = (daily && cJSON_IsArray(daily)) ? cJSON_GetArrayItem(daily, 0) : NULL;
    cJSON *humidity = today ? cJSON_GetObjectItem(today, "humidity") : NULL;

    if (cJSON_IsString(humidity)) {
        s_weather.humidity = atoi(humidity->valuestring);
    }
    cJSON_Delete(root);
}

/* 拉取一次天气：now（当前实况）+ daily（今日湿度）。now 成功即视为本次刷新成功。 */
static bool weather_fetch_once(void)
{
    char url_now[256];
    snprintf(url_now, sizeof(url_now),
             "https://api.seniverse.com/v3/weather/now.json"
             "?key=%s&location=%s&language=zh-Hans&unit=c",
             WEATHER_API_KEY, WEATHER_LOCATION);

    char url_daily[256];
    snprintf(url_daily, sizeof(url_daily),
             "https://api.seniverse.com/v3/weather/daily.json"
             "?key=%s&location=%s&language=zh-Hans&unit=c",
             WEATHER_API_KEY, WEATHER_LOCATION);

    char resp[WEATHER_RESP_BUF_SIZE];

    if (!http_get_body(url_now, resp, sizeof(resp))) {
        return false;
    }
    if (!weather_parse_now(resp)) {
        return false;
    }

    /* daily 只是补充湿度，失败不阻塞（湿度保持旧值/未知） */
    if (http_get_body(url_daily, resp, sizeof(resp))) {
        weather_parse_daily(resp);
    }

    s_has_data = true;
    return true;
}

/* 天气定时刷新任务：启动立即拉一次，成功后每 30 分钟一次，失败每 30 秒重试 */
static void weather_task(void *arg)
{
    while (1) {
        if (weather_fetch_once()) {
            ESP_LOGI(TAG, "updated: %s %dC 湿度%d%%",
                     s_weather.text, s_weather.temperature, s_weather.humidity);
            vTaskDelay(pdMS_TO_TICKS(WEATHER_REFRESH_MS));
        } else {
            ESP_LOGW(TAG, "fetch failed, retry in %d s", WEATHER_RETRY_MS / 1000);
            vTaskDelay(pdMS_TO_TICKS(WEATHER_RETRY_MS));
        }
    }
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

void MY_WEATHER_Init(void)
{
    xTaskCreate(weather_task, "weather", 8192, NULL, 5, NULL);
}

bool MY_WEATHER_get(weather_data_t *w)
{
    if (w == NULL || !s_has_data) {
        return false;
    }
    *w = s_weather;
    return true;
}

/* ------------------------------------------------------------------ */
/* 屏幕显示（LVGL，须在主循环任务中调用）                                */
/* ------------------------------------------------------------------ */

static lv_obj_t *s_weather_label = NULL;
static char s_last_weather[48] = "";

void MY_WEATHER_ui_init(lv_obj_t *parent)
{
    s_weather_label = lv_label_create(parent);
    lv_obj_set_style_text_font(s_weather_label, &lv_font_cn_14, 0);
    lv_obj_align(s_weather_label, LV_ALIGN_TOP_MID, 0, 84);
    lv_label_set_text(s_weather_label, "天气 --");
}

void MY_WEATHER_ui_tick(void)
{
    if (s_weather_label == NULL) {
        return;
    }

    char buf[48];
    weather_data_t w;
    if (!MY_WEATHER_get(&w)) {
        if (strcmp(s_last_weather, "天气 --") != 0) {
            lv_label_set_text(s_weather_label, "天气 --");
            strcpy(s_last_weather, "天气 --");
        }
        return;
    }

    /* 湿度未知（免费套餐拿不到）时显示 "--"，否则显示百分比 */
    if (w.humidity >= 0) {
        snprintf(buf, sizeof(buf), "%s %d°C 湿度%d%%",
                 w.text, w.temperature, w.humidity);
    } else {
        snprintf(buf, sizeof(buf), "%s %d°C", w.text, w.temperature);
    }
    if (strcmp(s_last_weather, buf) != 0) {
        lv_label_set_text(s_weather_label, buf);
        strcpy(s_last_weather, buf);
    }
}
