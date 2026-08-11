#ifndef __MY_WEATHER_H
#define __MY_WEATHER_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 最近一次从心知天气获取的天气数据 */
typedef struct {
    int  temperature;   /* 气温 ℃ */
    int  humidity;      /* 相对湿度 %，-1 表示未知（免费套餐拿不到时） */
    int  feels_like;    /* 体感温度 ℃，接口没返回时等于 temperature */
    char text[16];      /* 天气现象，如 "多云"（UTF-8） */
} weather_data_t;

/* 创建天气拉取任务（非阻塞）。每 30 分钟自动刷新一次，失败时 30 秒重试。
 * 注意：调用前需保证 WiFi 已连接。 */
void MY_WEATHER_Init(void);

/* 取最近一次缓存的天气数据，返回 true 表示数据有效 */
bool MY_WEATHER_get(weather_data_t *w);

/* --- 屏幕显示（LVGL，须在主循环任务中调用） --- */
struct _lv_obj_t;   /* 前置声明，避免本头文件依赖 lvgl */

/* 在 parent 屏上创建天气显示 label（位于时钟下方） */
void MY_WEATHER_ui_init(struct _lv_obj_t *parent);

/* 刷新天气显示，仅在文本变化时更新（由 LVGL 定时器驱动） */
void MY_WEATHER_ui_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* __MY_WEATHER_H */
