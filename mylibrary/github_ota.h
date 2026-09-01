#ifndef __GITHUB_OTA_H
#define __GITHUB_OTA_H


#include "esp_log.h"
#include "esp_system.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "my_mqtt.h"
#include "nvs_flash.h"

#include <stdbool.h>
#include <stdint.h>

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

/* OTA 升级进度。github_ota_get() 运行时写入，UI 定时器轮询读取：
 * 字段均为简单标量，读写原子，无需加锁。 */
typedef struct {
    bool active;      /* 正在下载固件 */
    bool done;        /* 本次升级已结束（成功或失败） */
    bool ok;          /* done 且成功（成功后马上重启，仅供界面短暂展示） */
    int  percent;     /* 0~100，下载进度 */
} ota_progress_t;

/* 取当前 OTA 进度快照。返回 false 表示参数非法；无 OTA 活动时 active=false */
bool ota_progress_get(ota_progress_t *p);

/* 复位进度状态：UI 在失败界面自动关闭后调用，清除本次结束标记 */
void ota_progress_reset(void);

#endif
