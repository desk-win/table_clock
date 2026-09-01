#ifndef __GITHUB_OTA_H
#define __GITHUB_OTA_H


#include "esp_log.h"
#include "esp_system.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "my_mqtt.h"
#include "nvs_flash.h"

/* 固件直链：GitHub 仓库文件，永久有效（无签名时效）。
 * github.com/.../raw/... 会 302 跳到 raw.githubusercontent.com，
 * esp_https_ota 会自动跟跳（重新建立到新 host 的连接）。 */
#define OTA_FW_URL     "https://github.com/desk-win/ota_clock/raw/refs/heads/main/OTA_BootLoader.bin"


void github_ota_get(const char *download_url, const char *version);
void ota_version_save(const char *ver);
bool ota_version_load(char *buf, size_t buf_size);
uint16_t n_ten(uint8_t n);
void version_cut(char *ver, uint8_t *data);
uint8_t version_compare(char *v1, char *v2);
void github_ota_check_task(void *arg);

#endif
