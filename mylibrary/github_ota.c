#include "github_ota.h"
#include "esp_crt_bundle.h"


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
