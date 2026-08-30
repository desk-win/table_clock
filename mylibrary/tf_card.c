#include "tf_card.h"


static char *TAG = "tf_card";

void tf_card_init(void){
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false, // 挂载失败时不自动格式化
        .max_files = 5,                  // 最多同时打开的文件数
        .allocation_unit_size = 16 * 1024
    };

    // SPI 总线初始化配置
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = TF_MOSI_PIN,
        .miso_io_num = TF_MISO_PIN,
        .sclk_io_num = TF_SCK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };

    esp_err_t ret = spi_bus_initialize(TF_SPI_HOST, &bus_cfg, SDSPI_DEFAULT_DMA);
    if (ret != ESP_OK) return;

    // SD 卡 SPI 接口设备配置
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = TF_CS_PIN;
    slot_config.host_id = TF_SPI_HOST;

    // 挂载 FAT 文件系统到指定路径（如 "/sdcard"）
    sdmmc_card_t *card;
    const char mount_point[] = "/sdcard";
    ret = esp_vfs_fat_sdspi_mount(mount_point, &host, &slot_config, &mount_config, &card);

    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "挂载失败(%s)\n", esp_err_to_name(ret));
        return;
    }
    ESP_LOGI(TAG, "SD 卡成功挂载至 %s\n", mount_point);

}


