#include "github_ota.h"
#include "esp_crt_bundle.h"
#include <string.h>


static const char *TAG = "HTTPS_OTA";

/**
 *  @brief 从服务器下载固件并写入Flash，成功后重启
 *  @param download_url 固件下载地址（github.com/.../raw/... 的 302 跳转
 *                       由 esp_https_ota 内部自动跟随）
 *  @note  esp_https_ota 会把固件写到下一个 OTA 分区，写入完成后 esp_restart()
 *         切到新分区启动。
 **/
void github_ota_get(const char *download_url){
    esp_http_client_config_t http_config = {
        .url = download_url,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
        .skip_cert_common_name_check = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };
    if(esp_https_ota(&ota_config) == ESP_OK){
        ESP_LOGI(TAG, "固件下载刷写成功");
        esp_restart();
    }else{
        ESP_LOGI(TAG, "OTA升级失败");
    }
}

/* 保存云端下发的版本号到 NVS（掉电不丢失） */
void ota_version_save(const char *ver)
{
    nvs_handle_t h;
    if (nvs_open("ota", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "cloud_ver", ver);
    nvs_commit(h);          // 必须 commit 才真正落盘
    nvs_close(h);
}

/* 读取上次保存的版本号，返回 false 表示还没有存过 */
bool ota_version_load(char *buf, size_t buf_size)
{
    nvs_handle_t h;
    if (nvs_open("ota", NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = buf_size;
    esp_err_t ret = nvs_get_str(h, "cloud_ver", buf, &len);
    nvs_close(h);
    return ret == ESP_OK;
}

/* 得到10的n-1次方 */
uint16_t n_ten(uint8_t n){
    uint16_t retun_num = 1;
    for (uint8_t i = 1; i < n; i++)
    {
        retun_num *= 10;
    }
    return retun_num;
}

/**
 *  @brief 按照“.”把版本号 "vX.Y.Z" 拆成三个十进制数
 *  @param ver 版本号，如 "v1.0.2"（下标0是'v'，从下标1开始解析）
 *  @param data 三位数组，分别放从左到右三个数
 */
void version_cut(char *ver, uint8_t *data){
    uint8_t part = 0;             /* 当前解析到第几个数（0/1/2） */
    uint8_t seg_start = 1;        /* 当前数字段的起始下标（跳过'v'） */

    /* 用 strlen 而不是 sizeof：ver 是 char* 指针，sizeof 只得到指针大小 */
    for (uint8_t i = 1; i <= strlen(ver); i++)
    {
        /* 遇到 '.' 或结尾 '\0'：把 [seg_start, i-1] 这一段数字合成一个数 */
        if (ver[i] == '.' || ver[i] == '\0')
        {
            uint8_t value = 0;
            for (uint8_t j = seg_start; j < i; j++)
            {
                /* 每一位数字乘它的位权再累加，如 "102" → 1*100 + 0*10 + 2 */
                value += (uint8_t)((ver[j] - '0') * n_ten(i - j));
            }
            data[part++] = value;
            seg_start = i + 1;    /* 下一段从 '.' 后面开始 */
        }
    }
}

/**
 *  @brief 工具函数，用来对比两个版本号，返回值：0相等，1v1的大，2v2的大
 *  @param v1 当前版本
 *  @param v2 从云平台获取的版本号
 */
uint8_t version_compare(char *v1, char *v2){
    /* 字符串完全一样，直接返回相等 */
    if (strcmp(v1, v2) == 0){
        return 0;
    }

    /* 拆成三段，逐位比较：先比大版本，再比小版本，最后比修订 */
    uint8_t d1[3] = {0};
    uint8_t d2[3] = {0};
    version_cut(v1, d1);
    version_cut(v2, d2);

    for (uint8_t i = 0; i < 3; i++){
        if (d1[i] > d2[i]){
            return 1;           /* v1 大 */
        }
        if (d1[i] < d2[i]){
            return 2;           /* v2 大 */
        }
    }
    return 0;                   /* 数值上相等，如 "v1.0.2" vs "v1.0.02" */
}

/**
 *  @brief 每隔20秒检查一下有没有下发新版本
 * 
 */
#define MQTT_REPORT_PERIOD_MS   20000

void github_ota_check_task(void *arg){
    while (1)
    {
        // 当s_connected等于true时说明已经连上平台了
        // 当s_has_cloud_data等于true说明有数据
        if ((s_connected == true) && (s_has_cloud_data == true)) {
            s_has_cloud_data = false;
            // 对比两个版本号，1是旧的
            char ver1[16] = {0},ver2[16] = {0};
            ota_version_load(ver1, sizeof(ver1));
            memcpy(ver2, s_cloud_data.firmware_version, strlen(s_cloud_data.firmware_version));
            uint8_t res = version_compare(ver1, ver2);
            if (res == 0){
                ESP_LOGI(TAG, "不用升级");
            }else if(res == 1){
                ESP_LOGI(TAG, "老旧版本，不用升级");
            }else if(res == 2){
                ESP_LOGI(TAG, "新版本，可以升级");
                // 将新版本号保存
                ota_version_save(s_cloud_data.firmware_version);
                github_ota_get(s_cloud_data.url);
            }

        }
        vTaskDelay(pdMS_TO_TICKS(MQTT_REPORT_PERIOD_MS));
    }
    
}
