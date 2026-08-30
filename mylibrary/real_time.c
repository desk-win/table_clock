#include "real_time.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_sntp.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config_store.h"

static const char *TAG = "real_time";

/* 阿里云 NTP 服务器（国内速度快、稳定）。如想多服务器冗余可加 ntp1/ntp2.aliyun.com，
 * 但需先把 sdkconfig 的 CONFIG_LWIP_SNTP_MAX_SERVERS 调大（默认 1）。 */
#define NTP_SERVER       "ntp.aliyun.com"
#define SYNC_TIMEOUT_MS  15000

/* 自动校时间隔：5 分钟。其余时间系统时钟由内部硬件定时器（esp_timer）累加，
 * 不访问网络。同步失败时照常走时，只是时间可能略有偏差。 */
#define SYNC_INTERVAL_MS (5 * 60 * 1000)

/* SNTP 同步成功标志，由同步回调置位 */
static volatile bool s_synced = false;

/* SNTP 同步完成回调（在 SNTP 内部任务上下文中执行，只做标志置位） */
static void time_sync_notification_cb(struct timeval *tv)
{
    s_synced = true;
    ESP_LOGI(TAG, "NTP time synchronized");
}

/* NTP 同步任务：设时区、初始化 SNTP、等待首次同步成功（或超时），随后自我删除。
 * SNTP 会按 sync_interval（默认 1 小时）持续自动校时，无需长期运行的任务。 */
static void real_time_task(void *arg)
{
    /* 使用配网时保存的时区（POSIX TZ 串），未配置则默认北京时间 CST-8 */
    char tz[CONFIG_STORE_TZ_MAX + 1] = "CST-8";
    config_store_get_tz(tz, sizeof(tz));
    setenv("TZ", tz, 1);
    tzset();
    ESP_LOGI(TAG, "timezone: %s", tz);

    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, NTP_SERVER);
    esp_sntp_set_time_sync_notification_cb(time_sync_notification_cb);
    esp_sntp_set_sync_interval(SYNC_INTERVAL_MS);   /* 默认 1 小时，改为 5 分钟 */
    esp_sntp_init();

    ESP_LOGI(TAG, "Waiting for NTP sync (%s)...", NTP_SERVER);

    int64_t start = esp_timer_get_time();
    while (!s_synced && (esp_timer_get_time() - start) < (int64_t)SYNC_TIMEOUT_MS * 1000) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (s_synced) {
        real_time_t t;
        REAL_TIME_get(&t);
        ESP_LOGI(TAG, "Time synced: %04d-%02d-%02d %02d:%02d:%02d",
                 t.year, t.month, t.day, t.hour, t.min, t.sec);
    } else {
        ESP_LOGW(TAG, "NTP sync timeout after %d ms", SYNC_TIMEOUT_MS);
    }

    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

void REAL_TIME_Init(void)
{
    xTaskCreate(real_time_task, "real_time", 4096, NULL, 5, NULL);
}

bool REAL_TIME_is_synced(void)
{
    return s_synced;
}

bool REAL_TIME_get(real_time_t *t)
{
    if (t == NULL || !s_synced) {
        return false;
    }

    time_t now;
    struct tm tm;
    if (time(&now) == (time_t)-1) {
        return false;
    }
    if (localtime_r(&now, &tm) == NULL) {
        return false;
    }

    t->year  = tm.tm_year + 1900;
    t->month = tm.tm_mon + 1;
    t->day   = tm.tm_mday;
    t->hour  = tm.tm_hour;
    t->min   = tm.tm_min;
    t->sec   = tm.tm_sec;
    t->wday  = tm.tm_wday;
    return true;
}

bool REAL_TIME_get_str(char *buf, size_t len)
{
    real_time_t t;
    if (buf == NULL || len == 0 || !REAL_TIME_get(&t)) {
        return false;
    }
    return snprintf(buf, len, "%04d-%02d-%02d %02d:%02d:%02d",
                    t.year, t.month, t.day, t.hour, t.min, t.sec) > 0;
}

/* ------------------------------------------------------------------ */
/* 屏幕时间显示（UI 相关，放在本模块以便复用）                           */
/* ------------------------------------------------------------------ */

static lv_obj_t *s_time_label = NULL;
static lv_obj_t *s_date_label = NULL;
static char s_last_time[16] = "";
static char s_last_date[24] = "";

/* tm_wday: 0=周日 ~ 6=周六 */
static const char *const s_weekday_abbr[] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};

/* 在 parent 屏上创建时间/日期两个 label。必须在 LVGL 主循环任务中调用。 */
void REAL_TIME_ui_init(lv_obj_t *parent)
{
    /* 时间：HH:MM:SS，大字 */
    s_time_label = lv_label_create(parent);
    lv_obj_set_style_text_font(s_time_label, &lv_font_montserrat_28, 0);
    lv_obj_align(s_time_label, LV_ALIGN_TOP_MID, 0, 24);
    lv_label_set_text(s_time_label, "--:--:--");

    /* 日期：YYYY-MM-DD 星期，小字 */
    s_date_label = lv_label_create(parent);
    lv_obj_set_style_text_font(s_date_label, &lv_font_montserrat_14, 0);
    lv_obj_align(s_date_label, LV_ALIGN_TOP_MID, 0, 62);
    lv_label_set_text(s_date_label, "----");
}

/* 刷新时间显示。由 LVGL 每秒定时器驱动（须在 LVGL 主循环任务中调用）。
 * 只在文本真正变化时更新，避免每帧触发无谓重绘。未同步时显示占位符。 */
void REAL_TIME_ui_tick(void)
{
    char time_buf[16], date_buf[24];
    if (s_time_label == NULL || s_date_label == NULL) {
        return;
    }

    real_time_t t;
    if (!REAL_TIME_get(&t)) {
        if (strcmp(s_last_time, "--:--:--") != 0) {
            lv_label_set_text(s_time_label, "--:--:--");
            lv_label_set_text(s_date_label, "----");
            strcpy(s_last_time, "--:--:--");
            strcpy(s_last_date, "----");
        }
        return;
    }

    snprintf(time_buf, sizeof(time_buf), "%02d:%02d:%02d", t.hour, t.min, t.sec);
    snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d %s",
             t.year, t.month, t.day, s_weekday_abbr[t.wday % 7]);

    if (strcmp(s_last_time, time_buf) != 0) {
        lv_label_set_text(s_time_label, time_buf);
        strcpy(s_last_time, time_buf);
    }
    if (strcmp(s_last_date, date_buf) != 0) {
        lv_label_set_text(s_date_label, date_buf);
        strcpy(s_last_date, date_buf);
    }
}
