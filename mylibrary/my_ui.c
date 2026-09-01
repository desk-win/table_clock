#include "my_ui.h"
#include "real_time.h"
#include "my_weather.h"
#include "github_ota.h"
#include "st7789.h"
#include "nvs_flash.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <dirent.h>
#include <sys/stat.h>
#include "device_monitor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

lv_obj_t *start_box;            // 起始界面
lv_obj_t *setting_box;          // 设置界面
lv_obj_t *weather_box;          // 天气界面
static lv_obj_t *clock_box;     // 时钟界面
lv_obj_t *file_box;             // 文件界面
lv_obj_t *device_box;           // 设备状态界面

/* 设备状态 LED 用 LVGL 定时器刷新（回调在 lvgl_task 里执行）。
 * 不能像以前那样放独立 FreeRTOS 任务里直接调 lv_led_*：LVGL 不是线程安全的，
 * 与渲染/布局任务并发操作对象树会踩坏指针，导致 LoadProhibited 崩溃。 */
static lv_timer_t *s_device_led_timer = NULL;

static void device_led_timer_cb(lv_timer_t *timer);

void create_setting_menu(void);
void create_weather_menu(void);
void create_clock_menu(void);
void create_file_menu(void);
void create_device_menu(void);


/* 大字字体：时钟数字用 48px（sdkconfig 已启用 CONFIG_LV_FONT_MONTSERRAT_48），
 * 天气中文用 28px 自定义中文字体（fonts/lv_font_cn_28.c，字符集同 lv_font_cn_14） */
LV_FONT_DECLARE(lv_font_montserrat_48);
LV_FONT_DECLARE(lv_font_cn_28);
LV_FONT_DECLARE(lv_font_cn_14);     /* 文件列表项 / 路径标题用 */

/* 在指定界面左上角创建一个“返回主菜单”按钮 */
static lv_obj_t *create_back_button(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, 10, 10);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, "back");
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

static void start_to_setting_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        if (setting_box == NULL) {              // 如果按键是第一次被按下
            create_setting_menu();
        } else {
            // 后面就不用重新创建，直接取消隐藏就行了
            lv_obj_clear_flag(setting_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void start_to_weather_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        if (weather_box == NULL) {              // 如果按键是第一次被按下
            create_weather_menu();
        } else {
            // 后面就不用重新创建，直接取消隐藏就行了
            lv_obj_clear_flag(weather_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void start_to_clock_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        if (clock_box == NULL) {                // 如果按键是第一次被按下
            create_clock_menu();
        } else {
            // 后面就不用重新创建，直接取消隐藏就行了
            lv_obj_clear_flag(clock_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void weather_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏天气界面，重新加载开始界面
        lv_obj_add_flag(weather_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void clock_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏时钟界面，重新加载开始界面
        lv_obj_add_flag(clock_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void setting_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏设置界面，重新加载开始界面
        lv_obj_add_flag(setting_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void start_to_file_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        if (file_box == NULL) {             // 如果按键是第一次被按下
            create_file_menu();
        } else {
            // 后面就不用重新创建，直接取消隐藏就行了
            lv_obj_clear_flag(file_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void file_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏文件界面，重新加载开始界面
        lv_obj_add_flag(file_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void start_to_device_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏设备界面，重新加载开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        
        if (device_box == NULL) {
            create_device_menu();          // 首次进入：创建界面 + 启动 LED 刷新任务
        } else {
            lv_obj_clear_flag(device_box, LV_OBJ_FLAG_HIDDEN);
            if (s_device_led_timer != NULL) {
                lv_timer_resume(s_device_led_timer);   // 再次进入：恢复返回时暂停的 LED 刷新定时器
            }
        }
    }
}

static void device_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        lv_timer_pause(s_device_led_timer);
        lv_obj_add_flag(device_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_button_icon(lv_obj_t *btn, const char *path)
{
    lv_obj_t *img = lv_image_create(btn);
    lv_image_set_src(img, path);
    lv_obj_center(img);
}

/* ------------------------------------------------------------------ */
/* 天气 / 时钟显示（数据复用 real_time / my_weather 模块已实现的获取接口）*/
/* ------------------------------------------------------------------ */

static lv_obj_t *s_weather_text_label = NULL;   // 天气现象，如“多云”
static lv_obj_t *s_weather_temp_label = NULL;   // 温度，如“24°C”
static lv_obj_t *s_weather_hum_label = NULL;    // 湿度，如“湿度 75%”
static lv_obj_t *s_clock_time_label = NULL;     // 时间，如“12:34:56”
static lv_obj_t *s_clock_date_label = NULL;     // 日期，如“2026-08-30 Sun”

/* tm_wday: 0=周日 ~ 6=周六 */
static const char *const s_weekday_abbr[] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};

/* 刷新天气显示，仅在天气界面创建后才有意义（由 LVGL 每秒定时器驱动） */
static void my_ui_weather_tick(void)
{
    if (s_weather_text_label == NULL) {
        return;
    }

    char buf[32];
    weather_data_t w;
    if (MY_WEATHER_get(&w)) {
        lv_label_set_text(s_weather_text_label, w.text);
        snprintf(buf, sizeof(buf), "%d°C", w.temperature);
        lv_label_set_text(s_weather_temp_label, buf);
        /* 湿度未知（免费套餐拿不到）时显示 "--" */
        if (w.humidity >= 0) {
            snprintf(buf, sizeof(buf), "湿度 %d%%", w.humidity);
        } else {
            snprintf(buf, sizeof(buf), "湿度 --");
        }
        lv_label_set_text(s_weather_hum_label, buf);
    } else {
        // 还没拉到数据（WiFi/天气任务未启动等），显示占位符
        lv_label_set_text(s_weather_text_label, "天气 --");
        lv_label_set_text(s_weather_temp_label, "");
        lv_label_set_text(s_weather_hum_label, "");
    }
}

/* 刷新时钟显示，仅在时钟界面创建后才有意义（由 LVGL 每秒定时器驱动） */
static void my_ui_clock_tick(void)
{
    if (s_clock_time_label == NULL) {
        return;
    }

    char time_buf[16], date_buf[24];
    real_time_t t;
    if (REAL_TIME_get(&t)) {
        snprintf(time_buf, sizeof(time_buf), "%02d:%02d:%02d", t.hour, t.min, t.sec);
        snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d %s",
                 t.year, t.month, t.day, s_weekday_abbr[t.wday % 7]);
        lv_label_set_text(s_clock_time_label, time_buf);
        lv_label_set_text(s_clock_date_label, date_buf);
    } else {
        // 还没同步时间，显示占位符
        lv_label_set_text(s_clock_time_label, "--:--:--");
        lv_label_set_text(s_clock_date_label, "----");
    }
}

/* 每秒刷新一次天气/时钟显示（在 LVGL 主循环任务中执行） */
static void ui_tick_cb(lv_timer_t *timer)
{
    my_ui_weather_tick();
    my_ui_clock_tick();
}

/* ------------------------------------------------------------------ */
/* OTA 升级进度界面：灰色全屏 + 进度条 + 百分比                        */
/* 进度由 github_ota.c 的 OTA 任务写入共享变量，本定时器在 LVGL 任务里 */
/* 轮询渲染——LVGL 非线程安全，不能在 OTA 任务里直接改控件。            */
/* ------------------------------------------------------------------ */

#define OTA_UI_POLL_MS      200
#define OTA_FAIL_HIDE_MS    3000

static lv_obj_t *s_ota_overlay = NULL;         /* 灰色全屏遮罩 */
static lv_obj_t *s_ota_status_label = NULL;    /* 状态文字：UPDATING... / UPDATE FAILED */
static lv_obj_t *s_ota_bar = NULL;             /* 进度条 */
static lv_obj_t *s_ota_percent_label = NULL;   /* 百分比文字 */
static uint32_t  s_ota_fail_ticks = 0;         /* 失败界面已显示多少拍，用于自动关闭 */

LV_FONT_DECLARE(lv_font_montserrat_28);        /* 百分比大字（sdkconfig 已启用） */

static void my_ui_ota_overlay_create(void)
{
    /* 全屏灰色遮罩，盖在所有界面之上 */
    s_ota_overlay = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(s_ota_overlay);
    lv_obj_set_size(s_ota_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_ota_overlay, lv_color_hex(0x808080), 0);  /* 灰色纯色背景 */
    lv_obj_set_style_bg_opa(s_ota_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_ota_overlay, 0, 0);
    lv_obj_clear_flag(s_ota_overlay, LV_OBJ_FLAG_SCROLLABLE);

    s_ota_status_label = lv_label_create(s_ota_overlay);
    lv_obj_set_style_text_font(s_ota_status_label, &lv_font_cn_28, 0);
    lv_obj_align(s_ota_status_label, LV_ALIGN_CENTER, 0, -60);
    lv_label_set_text(s_ota_status_label, "UPDATING...");

    s_ota_bar = lv_bar_create(s_ota_overlay);
    lv_obj_set_size(s_ota_bar, 220, 14);
    lv_obj_align(s_ota_bar, LV_ALIGN_CENTER, 0, 0);
    lv_bar_set_range(s_ota_bar, 0, 100);
    lv_bar_set_value(s_ota_bar, 0, LV_ANIM_OFF);

    s_ota_percent_label = lv_label_create(s_ota_overlay);
    lv_obj_set_style_text_font(s_ota_percent_label, &lv_font_montserrat_28, 0);
    lv_obj_align(s_ota_percent_label, LV_ALIGN_CENTER, 0, 40);
    lv_label_set_text(s_ota_percent_label, "0%");
}

static void my_ui_ota_tick_cb(lv_timer_t *timer)
{
    ota_progress_t p;
    if (!ota_progress_get(&p)) {
        return;
    }

    /* 首次检测到升级开始：自动跳入灰色进度界面 */
    if (p.active && s_ota_overlay == NULL) {
        my_ui_ota_overlay_create();
        s_ota_fail_ticks = 0;
    }
    if (s_ota_overlay == NULL) {
        return;
    }

    /* 刷新进度条和百分比 */
    lv_bar_set_value(s_ota_bar, p.percent, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_ota_percent_label, "%d%%", p.percent);

    if (!p.done) {
        return;   /* 下载中 */
    }

    if (p.ok) {
        /* 成功：固件马上重启，保持 100% 即可 */
        lv_label_set_text(s_ota_status_label, "DONE, REBOOTING...");
        return;
    }

    /* 失败：显示几秒后自动关闭，回到主界面方便重试 */
    lv_label_set_text(s_ota_status_label, "UPDATE FAILED");
    if (++s_ota_fail_ticks >= OTA_FAIL_HIDE_MS / OTA_UI_POLL_MS) {
        lv_obj_delete(s_ota_overlay);
        s_ota_overlay = NULL;
        s_ota_status_label = NULL;
        s_ota_bar = NULL;
        s_ota_percent_label = NULL;
        s_ota_fail_ticks = 0;
        ota_progress_reset();
    }
}

/* 创建 OTA 进度轮询定时器（须在 LVGL 主循环任务里调用，开机挂一次即可） */
static void my_ui_ota_init(void)
{
    lv_timer_create(my_ui_ota_tick_cb, OTA_UI_POLL_MS, NULL);
}

void create_start_menu(void){
    // 在当前界面上设置开始界面容器
    start_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(start_box, 240, 284);
    // 背景铺满整屏：去掉默认边框/内边距，禁止滚动，避免图片溢出出滚动条
    lv_obj_set_style_border_width(start_box, 0, 0);
    lv_obj_set_style_pad_all(start_box, 0, 0);
    lv_obj_remove_flag(start_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(start_box, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *img = lv_image_create(start_box);
    lv_image_set_src(img, "A:/icons/background.bin");
    lv_obj_set_pos(img, 0, 0);

    // 按键格式
    static lv_style_t button_style;
    lv_style_init(&button_style);
    lv_style_set_bg_color(&button_style, lv_color_hex(0x9BC28D));

    /* 天气按键 */
    lv_obj_t *weather_button = lv_button_create(start_box);
    lv_obj_set_size(weather_button, 60, 60);
    lv_obj_set_pos(weather_button, 15, 15);
    lv_obj_add_style(weather_button, &button_style, LV_STATE_DEFAULT);
    set_button_icon(weather_button, "A:/icons/weather.bin");
    // 天气按键绑定回调函数
    lv_obj_add_event_cb(weather_button, start_to_weather_event, LV_EVENT_CLICKED, NULL);
    /* 时钟按键 */
    lv_obj_t *clock_button = lv_button_create(start_box);
    lv_obj_set_size(clock_button, 60, 60);
    lv_obj_set_pos(clock_button, 90, 15);
    lv_obj_add_style(clock_button, &button_style, LV_STATE_DEFAULT);
    set_button_icon(clock_button, "A:/icons/clock.bin");
    // 时钟按键绑定回调函数
    lv_obj_add_event_cb(clock_button, start_to_clock_event, LV_EVENT_CLICKED, NULL);
    /* 设置按键 */
    lv_obj_t *setting_button = lv_button_create(start_box);
    lv_obj_set_size(setting_button, 60, 60);
    lv_obj_set_pos(setting_button, 165, 15);
    lv_obj_add_style(setting_button, &button_style, LV_STATE_DEFAULT);
    set_button_icon(setting_button, "A:/icons/setting.bin");
    // 设置按键绑定回调函数
    lv_obj_add_event_cb(setting_button, start_to_setting_event, LV_EVENT_CLICKED, NULL);

    /* 文件按键 */
    lv_obj_t *file_button = lv_button_create(start_box);
    lv_obj_set_size(file_button, 60, 60);
    lv_obj_set_pos(file_button, 15, 90);
    lv_obj_add_style(file_button, &button_style, LV_STATE_DEFAULT);
    set_button_icon(file_button, "A:/icons/file.bin");
    // 文件按键绑定回调函数
    lv_obj_add_event_cb(file_button, start_to_file_event, LV_EVENT_CLICKED, NULL);

    /* 设备状态按键 */
    lv_obj_t *device_button = lv_button_create(start_box);
    lv_obj_set_size(device_button, 60, 60);
    lv_obj_set_pos(device_button, 90, 90);
    lv_obj_add_style(device_button, &button_style, LV_STATE_DEFAULT);
    set_button_icon(device_button, "A:/icons/device.bin");
    lv_obj_add_event_cb(device_button, start_to_device_event, LV_EVENT_CLICKED, NULL);
    // 每秒刷新一次天气/时钟显示（需在 LVGL 主循环任务中调用）
    lv_timer_create(ui_tick_cb, 1000, NULL);

    // OTA 升级进度轮询（200ms 一次，检测到升级时自动弹灰色进度界面）
    my_ui_ota_init();
}

/* ------------------------------------------------------------------ */
/* 设置界面：屏幕背光亮度调节（NVS 掉电保存） + 当前固件版本显示       */
/* 文案用纯 ASCII：lv_font_cn_14/28 只含天气符号，汉字会显示成方框     */
/* ------------------------------------------------------------------ */

#define BL_NVS_NAMESPACE   "ui"       /* 亮度存储的 NVS 命名空间 */
#define BL_NVS_KEY         "bl_level" /* 亮度 0~100 */

static uint8_t s_brightness = 100;              /* 当前背光亮度 0~100，默认全亮 */
static lv_obj_t *s_brightness_val_label = NULL; /* 亮度数值标签（滑条回调里更新） */

/* 读回上次保存的亮度，没存过就保持默认 100 */
static void brightness_load(void)
{
    nvs_handle_t h;
    if (nvs_open(BL_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;
    int8_t v = -1;
    if (nvs_get_i8(h, BL_NVS_KEY, &v) == ESP_OK && v >= 0 && v <= 100) {
        s_brightness = (uint8_t)v;
    }
    nvs_close(h);
}

/* 保存亮度到 NVS（掉电不丢失） */
static void brightness_save(uint8_t level)
{
    nvs_handle_t h;
    if (nvs_open(BL_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i8(h, BL_NVS_KEY, (int8_t)level);
    nvs_commit(h);
    nvs_close(h);
}

/* 开机恢复上次保存的背光亮度（app_main 调用，此时 NVS 已初始化） */
void my_ui_backlight_restore(void)
{
    brightness_load();
    st7789_backlight_set(s_brightness);
}

/* 滑条回调：拖动时实时调亮度（显示同步更新），松手才写 NVS，减少 Flash 磨损 */
static void backlight_slider_event(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_VALUE_CHANGED) {
        s_brightness = (uint8_t)lv_slider_get_value(slider);
        st7789_backlight_set(s_brightness);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d%%", s_brightness);
        if (s_brightness_val_label) {
            lv_label_set_text(s_brightness_val_label, buf);
        }
    } else if (code == LV_EVENT_RELEASED) {
        brightness_save(s_brightness);
    }
}

void create_setting_menu(void){
    // 在当前界面上设置设置界面容器
    setting_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(setting_box, 240, 284);
    lv_obj_set_style_border_width(setting_box, 0, 0);
    lv_obj_set_style_pad_all(setting_box, 0, 0);
    lv_obj_remove_flag(setting_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(setting_box, LV_SCROLLBAR_MODE_OFF);

    // 返回主菜单按键
    create_back_button(setting_box, setting_to_start_event);

    /* ---- 屏幕背光亮度调节 ---- */
    brightness_load();                       // 读回上次亮度
    st7789_backlight_set(s_brightness);      // 首次进入设置页也同步一次当前亮度

    lv_obj_t *bl_label = lv_label_create(setting_box);
    lv_obj_set_style_text_font(bl_label, &lv_font_cn_14, 0);
    lv_obj_set_pos(bl_label, 30, 70);
    lv_label_set_text(bl_label, "Brightness");

    lv_obj_t *slider = lv_slider_create(setting_box);
    lv_obj_set_pos(slider, 30, 94);
    lv_obj_set_size(slider, 120, 20);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, s_brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x9BC28D), LV_PART_INDICATOR);
    lv_obj_add_event_cb(slider, backlight_slider_event, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, backlight_slider_event, LV_EVENT_RELEASED, NULL);

    s_brightness_val_label = lv_label_create(setting_box);
    lv_obj_set_style_text_font(s_brightness_val_label, &lv_font_montserrat_28, 0);
    lv_obj_align_to(s_brightness_val_label, slider, LV_ALIGN_OUT_RIGHT_MID, 12, 0);
    char bl_buf[8];
    snprintf(bl_buf, sizeof(bl_buf), "%d%%", s_brightness);
    lv_label_set_text(s_brightness_val_label, bl_buf);

    /* ---- 当前固件版本（从 NVS 读取，OTA 升级后重启即更新） ---- */
    lv_obj_t *ver_label = lv_label_create(setting_box);
    lv_obj_set_style_text_font(ver_label, &lv_font_cn_14, 0);
    lv_obj_set_pos(ver_label, 30, 160);
    lv_label_set_text(ver_label, "Firmware");

    lv_obj_t *ver_val_label = lv_label_create(setting_box);
    lv_obj_set_style_text_font(ver_val_label, &lv_font_montserrat_28, 0);
    lv_obj_set_pos(ver_val_label, 30, 182);
    char ver[32] = {0};
    lv_label_set_text(ver_val_label,
                      (ota_version_load(ver, sizeof(ver)) && ver[0] != '\0')
                          ? ver : "v1.0.0");
}

void create_weather_menu(void){
    // 在当前界面上设置天气界面容器
    weather_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(weather_box, 240, 284);

    // 返回主菜单按键
    create_back_button(weather_box, weather_to_start_event);

    // 显示内容不多，用大字排版：天气现象 / 温度 / 湿度三行
    s_weather_text_label = lv_label_create(weather_box);
    lv_obj_set_style_text_font(s_weather_text_label, &lv_font_cn_28, 0);
    lv_obj_align(s_weather_text_label, LV_ALIGN_TOP_MID, 0, 70);
    lv_label_set_text(s_weather_text_label, "天气 --");

    s_weather_temp_label = lv_label_create(weather_box);
    lv_obj_set_style_text_font(s_weather_temp_label, &lv_font_montserrat_48, 0);
    lv_obj_align(s_weather_temp_label, LV_ALIGN_TOP_MID, 0, 115);
    lv_label_set_text(s_weather_temp_label, "");

    s_weather_hum_label = lv_label_create(weather_box);
    lv_obj_set_style_text_font(s_weather_hum_label, &lv_font_cn_28, 0);
    lv_obj_align(s_weather_hum_label, LV_ALIGN_TOP_MID, 0, 180);
    lv_label_set_text(s_weather_hum_label, "");
}

void create_clock_menu(void){
    // 在当前界面上设置时钟界面容器
    clock_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(clock_box, 240, 284);

    // 返回主菜单按键
    create_back_button(clock_box, clock_to_start_event);

    // 显示内容不多，用大字排版：时间（48px）+ 日期（28px）
    s_clock_time_label = lv_label_create(clock_box);
    lv_obj_set_style_text_font(s_clock_time_label, &lv_font_montserrat_48, 0);
    lv_obj_align(s_clock_time_label, LV_ALIGN_TOP_MID, 0, 100);
    lv_label_set_text(s_clock_time_label, "--:--:--");

    s_clock_date_label = lv_label_create(clock_box);
    lv_obj_set_style_text_font(s_clock_date_label, &lv_font_montserrat_28, 0);
    lv_obj_align(s_clock_date_label, LV_ALIGN_TOP_MID, 0, 170);
    lv_label_set_text(s_clock_date_label, "----");
}

/* ------------------------------------------------------------------ */
/* 文件界面：浏览 TF 卡（FAT，挂载于 /sdcard）的目录与文件名            */
/* 文案用纯 ASCII（中文字体只含天气符号，避免显示成方框）              */
/* ------------------------------------------------------------------ */

#define FILE_ENTRY_MAX   60          /* 最多缓存多少条目录项 */
#define FILE_NAME_MAX    60          /* 文件名最大长度 */

typedef struct {
    char name[FILE_NAME_MAX];
    bool is_dir;
} file_entry_t;

static file_entry_t s_file_entries[FILE_ENTRY_MAX];
static int s_file_count = 0;
static char s_file_path[128] = "/sdcard";   /* 当前浏览路径，初始为挂载根目录 */
static lv_obj_t *s_file_list;               /* 文件列表（可滚动） */
static lv_obj_t *s_file_path_label;         /* 顶部路径标题 */
static lv_obj_t *s_file_status_label;       /* 底部状态栏 */

static void refresh_file_list(void);
static void file_list_click_event(lv_event_t *e);

/* 目录排前、文件排后，各自按名字排序 */
static int file_entry_cmp(const void *a, const void *b)
{
    const file_entry_t *ea = a, *eb = b;
    if (ea->is_dir != eb->is_dir) return ea->is_dir ? -1 : 1;
    return strcmp(ea->name, eb->name);
}

/* 扫描 path 目录，结果缓存到 s_file_entries */
static void scan_dir(const char *path)
{
    s_file_count = 0;

    DIR *dir = opendir(path);
    if (dir == NULL) {
        return;                   /* 目录打不开（TF 卡未挂载等），列表为空 */
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && s_file_count < FILE_ENTRY_MAX) {
        if (ent->d_name[0] == '.') continue;   /* 跳过隐藏文件（含 . 和 ..） */

        char full[512];   /* 足够装下 路径(127) + '/' + d_name(255) */
        snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);

        struct stat st;
        file_entry_t *e = &s_file_entries[s_file_count];
        strncpy(e->name, ent->d_name, FILE_NAME_MAX - 1);
        e->name[FILE_NAME_MAX - 1] = '\0';
        e->is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        s_file_count++;
    }
    closedir(dir);

    qsort(s_file_entries, s_file_count, sizeof(file_entry_t), file_entry_cmp);
}

/* 往列表加一项（中文字体没有多余字符，列表项文案保持 ASCII） */
static void file_list_add_entry(const char *text, int idx)
{
    lv_obj_t *btn = lv_list_add_button(s_file_list, NULL, text);
    lv_obj_t *lab = lv_obj_get_child(btn, 0);   /* icon 为 NULL，第 0 个子对象就是 label */
    lv_obj_set_style_text_font(lab, &lv_font_cn_14, 0);
    lv_obj_set_style_text_color(lab, lv_color_black(), 0);
    lv_label_set_long_mode(lab, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_add_event_cb(btn, file_list_click_event, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
}

/* 重新扫描当前路径并重建列表 */
static void refresh_file_list(void)
{
    lv_obj_clean(s_file_list);            /* 清掉旧列表项 */
    scan_dir(s_file_path);

    if (strcmp(s_file_path, "/sdcard") != 0) {   /* 根目录不显示 ".." */
        file_list_add_entry("..", -1);
    }

    if (s_file_count == 0) {
        file_list_add_entry("(empty / no TF card)", -2);
    }

    for (int i = 0; i < s_file_count; i++) {
        char label[FILE_NAME_MAX + 8];
        if (s_file_entries[i].is_dir) {
            snprintf(label, sizeof(label), "[DIR] %s", s_file_entries[i].name);
        } else {
            snprintf(label, sizeof(label), "%s", s_file_entries[i].name);
        }
        file_list_add_entry(label, i);
    }

    lv_label_set_text(s_file_path_label, s_file_path);
    lv_label_set_text(s_file_status_label, "");
}

/* 列表项点击：idx < 0 为特殊项（-1 = ".." 返回上一级） */
static void file_list_click_event(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0) {
        if (idx == -1) {                          /* ".." 返回上一级 */
            char *slash = strrchr(s_file_path, '/');
            if (slash != NULL) *slash = '\0';
            refresh_file_list();
        }
        return;
    }

    if (s_file_entries[idx].is_dir) {
        /* 进入子目录 */
        size_t len = strlen(s_file_path);
        if (len + 1 + strlen(s_file_entries[idx].name) + 1 <= sizeof(s_file_path)) {
            snprintf(s_file_path + len, sizeof(s_file_path) - len, "/%s",
                     s_file_entries[idx].name);
            refresh_file_list();
        }
    } else {
        /* 文件：A 档仅浏览，暂不打开，底部提示一下文件名作反馈 */
        lv_label_set_text(s_file_status_label, s_file_entries[idx].name);
    }
}

void create_file_menu(void){
    // 在当前界面上设置文件界面容器
    file_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(file_box, 240, 284);
    lv_obj_set_style_border_width(file_box, 0, 0);
    lv_obj_set_style_pad_all(file_box, 0, 0);
    lv_obj_remove_flag(file_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(file_box, LV_SCROLLBAR_MODE_OFF);

    // 返回主菜单按键
    create_back_button(file_box, file_to_start_event);

    // 顶部显示当前浏览路径
    s_file_path_label = lv_label_create(file_box);
    lv_obj_set_style_text_font(s_file_path_label, &lv_font_cn_14, 0);
    lv_obj_set_pos(s_file_path_label, 10, 44);

    // 文件列表：可触摸滚动
    s_file_list = lv_list_create(file_box);
    lv_obj_set_size(s_file_list, 240, 200);
    lv_obj_set_pos(s_file_list, 0, 66);

    // 底部状态栏：点中文件时反馈文件名
    s_file_status_label = lv_label_create(file_box);
    lv_obj_set_style_text_font(s_file_status_label, &lv_font_cn_14, 0);
    lv_obj_align(s_file_status_label, LV_ALIGN_BOTTOM_MID, 0, -4);

    refresh_file_list();
}

lv_obj_t *red_led1, *green_led1;
lv_obj_t *red_led2, *green_led2;
lv_obj_t *red_led3, *green_led3;

void create_device_menu(void){
    device_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(device_box, 240, 284);
    lv_obj_set_style_border_width(device_box, 0, 0);
    lv_obj_set_style_pad_all(device_box, 0, 0);
    lv_obj_remove_flag(device_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(device_box, LV_SCROLLBAR_MODE_OFF);

    create_back_button(device_box, device_to_start_event);

    // 创建翻页容器 Tileview
    lv_obj_t *device_list = lv_tileview_create(device_box);
    lv_obj_set_size(device_list, 240, 209);
    lv_obj_set_pos(device_list, 0, 75);
    lv_obj_set_scrollbar_mode(device_list, LV_SCROLLBAR_MODE_OFF); // 隐藏 Tileview 滚动条
    
    // 设置背景色
    lv_obj_set_style_bg_color(device_list, lv_color_hex(0x9BC28D), LV_STATE_DEFAULT);

    // 第一个页面显示电脑设备状态
    lv_obj_t *tile1 = lv_tileview_add_tile(device_list, 0, 0, LV_DIR_RIGHT);
    lv_obj_t *tile1_img = lv_image_create(tile1);
    lv_image_set_src(tile1_img, "A:/icons/computer.bin");
    lv_obj_set_pos(tile1_img, 70, 20);
    red_led1 = lv_led_create(tile1);
    green_led1 = lv_led_create(tile1);
    lv_obj_align(red_led1, LV_ALIGN_BOTTOM_MID, 20, 0);
    lv_obj_align(green_led1, LV_ALIGN_BOTTOM_MID, -20, 0);
    lv_led_set_color(red_led1, lv_color_hex(0xFF0303));
    lv_led_set_color(green_led1, lv_color_hex(0x01FF00));
    lv_led_set_brightness(red_led1, 200);
    lv_led_set_brightness(green_led1, 200);
    // 第二个页面显示手机设备状态
    lv_obj_t *tile2 = lv_tileview_add_tile(device_list, 1, 0, LV_DIR_LEFT | LV_DIR_RIGHT);
    lv_obj_t *tile2_img = lv_image_create(tile2);
    lv_image_set_src(tile2_img, "A:/icons/phone.bin");
    lv_obj_set_pos(tile2_img, 70, 20);
    red_led2 = lv_led_create(tile2);
    green_led2 = lv_led_create(tile2);
    lv_obj_align(red_led2, LV_ALIGN_BOTTOM_MID, 20, 0);
    lv_obj_align(green_led2, LV_ALIGN_BOTTOM_MID, -20, 0);
    lv_led_set_color(red_led2, lv_color_hex(0xFF0303));
    lv_led_set_color(green_led2, lv_color_hex(0x01FF00));
    lv_led_set_brightness(red_led2, 200);
    lv_led_set_brightness(green_led2, 200);
     // 第三个页面显示路由器设备状态
    lv_obj_t *tile3 = lv_tileview_add_tile(device_list, 2, 0, LV_DIR_LEFT);
    lv_obj_t *tile3_img = lv_image_create(tile3);
    lv_image_set_src(tile3_img, "A:/icons/router.bin");
    lv_obj_set_pos(tile3_img, 70, 20);
    red_led3 = lv_led_create(tile3);
    green_led3 = lv_led_create(tile3);
    lv_obj_align(red_led3, LV_ALIGN_BOTTOM_MID, 20, 0);
    lv_obj_align(green_led3, LV_ALIGN_BOTTOM_MID, -20, 0);
    lv_led_set_color(red_led3, lv_color_hex(0xFF0303));
    lv_led_set_color(green_led3, lv_color_hex(0x01FF00));
    lv_led_set_brightness(red_led3, 200);
    lv_led_set_brightness(green_led3, 200);

    /* 用 LVGL 定时器每 1 秒刷新一次 LED：回调跑在 LVGL 主循环任务里，
     * 不会与 lv_timer_periodic_handler 并发访问对象树 */
    s_device_led_timer = lv_timer_create(device_led_timer_cb, 1000, NULL);
}

// 1秒钟检查一下设备状态并更新LED灯（LVGL 定时器回调，运行在 LVGL 主循环任务中）
static void device_led_timer_cb(lv_timer_t *timer){
        if (device_st.computer_state == true){
            lv_led_on(green_led1);
            lv_led_off(red_led1);
        }else{
            lv_led_off(green_led1);
            lv_led_on(red_led1);
        }

        if (device_st.phone_state == true){
            lv_led_on(green_led2);
            lv_led_off(red_led2);
        }else{
            lv_led_off(green_led2);
            lv_led_on(red_led2);
        }

        if (device_st.router_state == true){
            lv_led_on(green_led3);
            lv_led_off(red_led3);
        }else{
            lv_led_off(green_led3);
            lv_led_on(red_led3);
        }
}
