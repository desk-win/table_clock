#include "my_ota.h"

#define BUFFSIZE 1024

static const char *TAG = "my_ota";
static char ota_write_data[BUFFSIZE + 1] = { 0 };

/* ================================================================ */
/* 固件下载地址                                                       */
/* 格式: "http://server_ip:port/firmware.bin"                       */
/* 例:   "http://192.168.1.100:8080/OTA_BootLoader.bin"             */
/*                                                                  */
/* 如需 HTTPS，需要将服务器证书以二进制形式嵌入，参考 ESP-IDF 文档：   */
/*   https://docs.espressif.com/projects/esp-idf/en/latest/         */
/*           esp32/api-reference/protocols/esp_http_client.html      */
/* ================================================================ */
#define OTA_FIRMWARE_URL   "http://192.168.4.1:8080/OTA_BootLoader.bin"

/* ------------------------------------------------------------------ */
/* 工具函数                                                             */
/* ------------------------------------------------------------------ */

static void http_cleanup(esp_http_client_handle_t client)
{
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
}

static void task_fatal_error(void)
{
    ESP_LOGE(TAG, "Fatal error, deleting task...");
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/* OTA 升级核心任务                                                     */
/* ------------------------------------------------------------------ */

static void ota_update_task(void *pvParameter)
{
    esp_err_t err;
    esp_ota_handle_t update_handle = 0;
    const esp_partition_t *update_partition = NULL;

    ESP_LOGI(TAG, "Starting OTA update...");

    /* 获取当前运行分区信息（仅用于日志和版本检查） */
    const esp_partition_t *configured = esp_ota_get_boot_partition();
    const esp_partition_t *running = esp_ota_get_running_partition();

    if (configured != running) {
        ESP_LOGW(TAG, "Configured OTA boot partition at 0x%08"PRIx32
                 ", but running from 0x%08"PRIx32,
                 configured->address, running->address);
    }
    ESP_LOGI(TAG, "Running partition type %d subtype %d (offset 0x%08"PRIx32")",
             running->type, running->subtype, running->address);

    /* 配置 HTTP 客户端 */
    esp_http_client_config_t http_config = {
        .url = OTA_FIRMWARE_URL,
        .timeout_ms = 5000,
        .keep_alive_enable = true,
    };

    esp_http_client_handle_t client = esp_http_client_init(&http_config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialise HTTP connection");
        task_fatal_error();
        return;
    }

    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open HTTP connection: %s", esp_err_to_name(err));
        http_cleanup(client);
        task_fatal_error();
        return;
    }
    esp_http_client_fetch_headers(client);

    /* 获取下一个可用 OTA 分区 */
    update_partition = esp_ota_get_next_update_partition(NULL);
    assert(update_partition != NULL);
    ESP_LOGI(TAG, "Writing to partition subtype %d at offset 0x%"PRIx32,
             update_partition->subtype, update_partition->address);

    /* -------------------------------------------------------------- */
    /* 下载并写入固件                                                     */
    /* -------------------------------------------------------------- */
    int binary_file_length = 0;
    bool image_header_was_checked = false;

    while (1) {
        int data_read = esp_http_client_read(client, ota_write_data, BUFFSIZE);
        if (data_read < 0) {
            ESP_LOGE(TAG, "Error: data read error");
            http_cleanup(client);
            task_fatal_error();
            return;
        } else if (data_read > 0) {
            if (image_header_was_checked == false) {
                /* 检查固件头信息（版本号等） */
                esp_app_desc_t new_app_info;
                if (data_read > sizeof(esp_image_header_t)
                        + sizeof(esp_image_segment_header_t)
                        + sizeof(esp_app_desc_t)) {
                    memcpy(&new_app_info,
                           &ota_write_data[sizeof(esp_image_header_t)
                                          + sizeof(esp_image_segment_header_t)],
                           sizeof(esp_app_desc_t));
                    ESP_LOGI(TAG, "New firmware version: %s", new_app_info.version);

                    esp_app_desc_t running_app_info;
                    if (esp_ota_get_partition_description(running, &running_app_info) == ESP_OK) {
                        ESP_LOGI(TAG, "Running firmware version: %s", running_app_info.version);
                    }

                    /* 版本相同则跳过更新 */
                    if (memcmp(new_app_info.version, running_app_info.version,
                               sizeof(new_app_info.version)) == 0) {
                        ESP_LOGW(TAG, "Version is the same as running. Skip update.");
                        http_cleanup(client);
                        vTaskDelete(NULL);
                        return;
                    }

                    image_header_was_checked = true;

                    err = esp_ota_begin(update_partition,
                                        OTA_WITH_SEQUENTIAL_WRITES,
                                        &update_handle);
                    if (err != ESP_OK) {
                        ESP_LOGE(TAG, "esp_ota_begin failed (%s)", esp_err_to_name(err));
                        http_cleanup(client);
                        esp_ota_abort(update_handle);
                        task_fatal_error();
                        return;
                    }
                    ESP_LOGI(TAG, "esp_ota_begin succeeded");
                } else {
                    ESP_LOGE(TAG, "Received package is not fit len");
                    http_cleanup(client);
                    esp_ota_abort(update_handle);
                    task_fatal_error();
                    return;
                }
            }

            err = esp_ota_write(update_handle, (const void *)ota_write_data, data_read);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "esp_ota_write failed (%s)", esp_err_to_name(err));
                http_cleanup(client);
                esp_ota_abort(update_handle);
                task_fatal_error();
                return;
            }
            binary_file_length += data_read;
            ESP_LOGD(TAG, "Written image length %d", binary_file_length);

        } else if (data_read == 0) {
            /* 连接关闭 */
            if (errno == ECONNRESET || errno == ENOTCONN) {
                ESP_LOGE(TAG, "Connection closed, errno = %d", errno);
                break;
            }
            if (esp_http_client_is_complete_data_received(client) == true) {
                ESP_LOGI(TAG, "Data download complete");
                break;
            }
        }
    }

    ESP_LOGI(TAG, "Total written binary data length: %d", binary_file_length);

    if (esp_http_client_is_complete_data_received(client) != true) {
        ESP_LOGE(TAG, "Error: incomplete file received");
        http_cleanup(client);
        esp_ota_abort(update_handle);
        task_fatal_error();
        return;
    }

    /* 结束 OTA 写入（此处会校验固件完整性） */
    err = esp_ota_end(update_handle);
    if (err != ESP_OK) {
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            ESP_LOGE(TAG, "Image validation failed, image is corrupted");
        } else {
            ESP_LOGE(TAG, "esp_ota_end failed (%s)", esp_err_to_name(err));
        }
        http_cleanup(client);
        task_fatal_error();
        return;
    }

    /* 设置新固件分区为启动分区 */
    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed (%s)", esp_err_to_name(err));
        http_cleanup(client);
        task_fatal_error();
        return;
    }

    ESP_LOGI(TAG, "OTA update successful! Rebooting...");
    http_cleanup(client);
    esp_restart();
}

/* ------------------------------------------------------------------ */
/* 对外接口：启动 OTA 升级任务                                           */
/* 注意：调用本函数前需要确保 WiFi 已连接                                */
/* ------------------------------------------------------------------ */
void OTA_Task(void)
{
    xTaskCreate(&ota_update_task, "ota_update", 8192, NULL, 5, NULL);
}
