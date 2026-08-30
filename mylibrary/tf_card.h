#ifndef __TF_CARD_H
#define __TF_CARD_H


#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"

#define TF_SPI_HOST    SPI3_HOST
#define TF_CS_PIN       GPIO_NUM_1
#define TF_MOSI_PIN     GPIO_NUM_2
#define TF_SCK_PIN      GPIO_NUM_8
#define TF_MISO_PIN     GPIO_NUM_15

void tf_card_init(void);


#endif
