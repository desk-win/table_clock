#include "config_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "config_store";

/* NVS 命名空间与键 */
#define NVS_NAMESPACE   "config"
#define NVS_KEY_SSID    "ssid"
#define NVS_KEY_PASS    "pass"
#define NVS_KEY_TZ      "tz"

/* 未配置时区时的默认值（北京时间，POSIX TZ 串） */
static const char DEFAULT_TZ[] = "CST-8";

/* 从 NVS 读取一个字符串，成功且非空返回 true */
static bool store_get_str(const char *key, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = out_len;
    esp_err_t ret = nvs_get_str(h, key, out, &len);
    nvs_close(h);
    return (ret == ESP_OK && out[0] != '\0');
}

/* 写入一个字符串并 commit */
static bool store_set_str(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t ret = nvs_set_str(h, key, val);
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "save %s failed: %s", key, esp_err_to_name(ret));
    }
    return ret == ESP_OK;
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

bool config_store_has_wifi(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    esp_err_t ret = nvs_get_str(h, NVS_KEY_SSID, NULL, &len);   /* 只查长度，判断键是否存在 */
    nvs_close(h);
    return (ret == ESP_OK && len > 0);
}

bool config_store_get_wifi(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    if (!store_get_str(NVS_KEY_SSID, ssid, ssid_len)) {
        return false;
    }
    if (!store_get_str(NVS_KEY_PASS, pass, pass_len)) {
        return false;
    }
    return true;
}

bool config_store_set_wifi(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t ret = nvs_set_str(h, NVS_KEY_SSID, ssid);
    if (ret == ESP_OK) {
        ret = nvs_set_str(h, NVS_KEY_PASS, pass);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "save wifi failed: %s", esp_err_to_name(ret));
    }
    return ret == ESP_OK;
}

bool config_store_get_tz(char *tz, size_t tz_len)
{
    if (store_get_str(NVS_KEY_TZ, tz, tz_len)) {
        return true;
    }
    /* 未配置时区：写入并返回默认值 */
    strncpy(tz, DEFAULT_TZ, tz_len - 1);
    tz[tz_len - 1] = '\0';
    return true;
}

bool config_store_set_tz(const char *tz)
{
    return store_set_str(NVS_KEY_TZ, tz);
}
