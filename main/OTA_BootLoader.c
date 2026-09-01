#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "lvgl_port.h"
#include "lvgl.h"
#include "background_lvgl.h"
#include "my_wifi.h"
#include "real_time.h"
#include "my_weather.h"
#include "my_mqtt.h"
#include "github_ota.h"
#include "my_ui.h"
#include "tf_card.h"
#include "device_monitor.h"

/* LVGL 渲染/动画/触摸 主循环任务栈大小：软件渲染的遮罩计算在栈上临时分配，
 * 太小会 stack overflow */
#define LVGL_TASK_STACK_SIZE   16384


// static lv_obj_t * screen1;

/* 版本号复用天气的中文字体（lv_font_cn_14 含 ASCII 0x20-0x7E，见 fonts/lv_font_cn_14.c） */
LV_FONT_DECLARE(lv_font_cn_14);

/* 每秒刷新一次屏幕时钟和天气（调 real_time / my_weather 模块的刷新函数） */
static void clock_update_cb(lv_timer_t *timer)
{
    REAL_TIME_ui_tick();
    MY_WEATHER_ui_tick();
}

/* LVGL 主循环任务：驱动渲染/动画/触摸。用独立高栈任务，避免在 app_main
 * 的小栈(默认 3584B)里做软件渲染导致 stack overflow。 */
static void lvgl_task(void *arg)
{
    create_start_menu();

    /* LVGL 主循环：驱动渲染/动画/触摸，不能省 */
    while (1) {
        lv_timer_periodic_handler();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* APP代码部分（生成bin文件） */
void app_main(void)
{
    
    
    /* 初始化屏幕 + 背光 + 触摸 + LVGL 显示/输入设备 */

    lvgl_port_init();
    WIFI_Task();
    REAL_TIME_Init();
    MY_WEATHER_Init();
    MY_MQTT_Init();
    tf_card_init();
    device_monitor_init();   /* 局域网设备监控：ICMP 探测电脑/手机/路由器在线状态 */
    my_ui_backlight_restore();   /* 开机恢复设置页保存的背光亮度 */
// 初次烧录置1将初始版本号置v1.0.0
#if 0
    ota_version_save("v1.0.0");
#endif
    xTaskCreate(github_ota_check_task, "github_ota_check", 8192, NULL, 5, NULL);
    xTaskCreatePinnedToCore(lvgl_task, "lvgl", LVGL_TASK_STACK_SIZE, NULL, 5, NULL, 0);
}

