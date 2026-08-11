#include "github_ota.h"



static const char *TAG = "HTTPS_OTA";

/**
 *  @brief 从Github获取bin文件并写入Flash
 *  @param downlaod_url 传入的GitHub文件地址
 *  
 **/
void github_ota_get(const char *download_url){
    esp_http_client_config_t http_config = {
        .url = download_url,
        .timeout_ms = 15000,                  // 连接 GitHub 建议将超时设大一点（15 秒）
        .keep_alive_enable = true,            // 开启长连接
        .skip_cert_common_name_check = true, // 调试阶段可跳过域名校验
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
