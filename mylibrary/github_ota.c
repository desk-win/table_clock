#include "github_ota.h"
#include "esp_crt_bundle.h"
#include <string.h>
#include <stdio.h>


static const char *TAG = "HTTPS_OTA";

/**
 *  @brief 从服务器下载固件并写入Flash，成功后重启
 *  @param download_url 固件下载地址（github.com/.../raw/... 的 302 跳转
 *                       由 esp_https_ota 内部自动跟随）
 *  @param version 本次升级到的新版本号，刷写成功后才写入 NVS
 *  @note  esp_https_ota 会把固件写到下一个 OTA 分区，写入完成后 esp_restart()
 *         切到新分区启动。
 **/
void github_ota_get(const char *download_url, const char *version){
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
        /* 刷写成功后再存新版本号：若下载失败/校验不过，版本不变，
         * 下次检查仍会判定"新版本"并重试升级 */
        if (version != NULL && version[0] != '\0') {
            ota_version_save(version);
        }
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
 *  @brief 按照“.”把版本号拆成最多三个十进制数
 *  @param ver 版本号，兼容 "v1.0.2" 与 "1.0.2" 两种格式（可选的前缀 'v'/'V'）
 *  @param data 三位数组，分别放从左到右三个数；超过 3 段的版本只取前 3 段，防越界
 */
void version_cut(char *ver, uint8_t *data){
    uint8_t part = 0;             /* 当前解析到第几段（0/1/2），最多写 3 个 */
    uint8_t seg_start = 0;        /* 当前数字段的起始下标 */
    if (ver[0] == 'v' || ver[0] == 'V') {
        seg_start = 1;            /* 有 'v' 前缀就跳过，保证 "v1.0.0"/"1.0.0" 解析一致 */
    }

    /* 用 strlen 而不是 sizeof：ver 是 char* 指针，sizeof 只得到指针大小 */
    for (uint8_t i = 1; i <= strlen(ver); i++)
    {
        /* 遇到 '.' 或结尾 '\0'：把 [seg_start, i-1] 这一段数字合成一个数 */
        if (ver[i] == '.' || ver[i] == '\0')
        {
            if (part < 3) {       /* 只取前 3 段，超出则忽略，避免写越界 */
                uint16_t value = 0, mult = 1;
                /* 从低位往高位累加：digit*mult（mult 每次×10），
                 * 比原来的 n_ten() 位权方式更直接，段超过 4 位也不会溢出 */
                for (uint8_t j = i; j > seg_start; j--) {
                    char c = ver[j - 1];
                    if (c < '0' || c > '9') {   /* 段里混入非数字按 0 处理 */
                        value = 0;
                        break;
                    }
                    value += (uint16_t)((c - '0') * mult);
                    mult *= 10;
                }
                data[part] = (uint8_t)(value & 0xFF);  /* 段超 255 截断，合理范围内不会 */
            }
            part++;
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
        // s_connected == true 说明已连上平台；
        // MY_MQTT_get_cloud_data() 在锁内取下发数据快照，并消费掉标志位，
        // 避免与 MQTT 事件回调并发读写 s_cloud_data 读到半写状态。
        device_data_t d;
        if ((s_connected == true) && MY_MQTT_get_cloud_data(&d)) {
            // 对比两个版本号，1是旧的
            char ver1[16] = {0};
            char ver2[sizeof(d.firmware_version)] = {0};   // 与字段等长，防栈溢出
            ota_version_load(ver1, sizeof(ver1));
            snprintf(ver2, sizeof(ver2), "%s", d.firmware_version);
            uint8_t res = version_compare(ver1, ver2);
            if (res == 0){
                ESP_LOGI(TAG, "不用升级");
            }else if(res == 1){
                ESP_LOGI(TAG, "老旧版本，不用升级");
            }else if(res == 2){
                ESP_LOGI(TAG, "新版本，可以升级");
                // 版本号在固件刷写成功后再保存（github_ota_get 内部），
                // 避免下载失败时误判已是最新、导致不再重试
                github_ota_get(d.url, d.firmware_version);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MQTT_REPORT_PERIOD_MS));
    }

}
