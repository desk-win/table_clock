#ifndef __ST7789_H
#define __ST7789_H

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"


void st7789_init(void);
void st7789_background(uint8_t button);
void st7789_backlight_set(uint8_t level);   /* 背光亮度 0~100%，LEDC PWM 调节 */
void st7789_flush(int x1, int x2, int y1, int y2, void *data);

/* SPI DMA 把一次 flush 的颜色数据真正发完后的回调（ISR 上下文，保持轻量） */
typedef void (*st7789_flush_done_cb_t)(void);
void st7789_set_flush_done_cb(st7789_flush_done_cb_t cb);

#endif
