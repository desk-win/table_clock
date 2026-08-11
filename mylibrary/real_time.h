#ifndef __REAL_TIME_H
#define __REAL_TIME_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 本地时间结构（已换算为北京时间 CST-8） */
typedef struct {
    int year;      /* 年，如 2026        */
    int month;     /* 月 1~12            */
    int day;       /* 日 1~31            */
    int hour;      /* 时 0~23            */
    int min;       /* 分 0~59            */
    int sec;       /* 秒 0~59            */
    int wday;      /* 星期 0=周日 ~ 6=周六 */
} real_time_t;

/* 创建 NTP 时间同步任务（非阻塞，任务内部等 WiFi 同步完成后自我删除）。
 * 注意：调用前需保证 WiFi 已连接。 */
void REAL_TIME_Init(void);

/* 时间是否已成功与 NTP 同步 */
bool REAL_TIME_is_synced(void);

/* 取当前北京时间，填入 t。返回 true 表示成功且时间有效。 */
bool REAL_TIME_get(real_time_t *t);

/* 格式化为 "YYYY-MM-DD HH:MM:SS" 字符串，返回是否成功 */
bool REAL_TIME_get_str(char *buf, size_t len);

/* --- 屏幕时间显示（LVGL，须在主循环任务中调用） --- */
struct _lv_obj_t;   /* 前置声明，避免本头文件依赖 lvgl */

/* 在 parent 屏上创建时间（HH:MM:SS 大字）和日期（YYYY-MM-DD 星期）两个 label */
void REAL_TIME_ui_init(struct _lv_obj_t *parent);

/* 每秒由 LVGL 定时器调用一次，刷新时间/日期，仅在文本变化时更新 */
void REAL_TIME_ui_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* __REAL_TIME_H */
