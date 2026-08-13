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


/* LVGL 渲染/动画/触摸 主循环任务栈大小：软件渲染的遮罩计算在栈上临时分配，
 * 太小会 stack overflow */
#define LVGL_TASK_STACK_SIZE   16384


static lv_obj_t * screen1;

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
    screen1 = lv_obj_create(NULL);

    /* 背景图：RGB565 数据在 flash（const 数组，内存映射直接读取），
     * LVGL 分块逐行渲染，不会把整图搬上栈，不会 stack overflow。
     * 放到最底层，时钟/天气控件叠在它上面 */
    lv_obj_t * bg = lv_image_create(screen1);
    lv_image_set_src(bg, &bg_img);
    lv_obj_set_pos(bg, 0, 0);
    lv_obj_move_to_index(bg, 0);

    /* 顶部的实时时钟：时间大字 + 日期小字，下方天气/温湿度 */
    REAL_TIME_ui_init(screen1);
    MY_WEATHER_ui_init(screen1);
    lv_scr_load(screen1);

    /* 每秒触发一次时钟刷新（在 LVGL 主循环任务里执行） */
    lv_timer_create(clock_update_cb, 1000, NULL);

    /* LVGL 主循环：驱动渲染/动画/触摸，不能省 */
    while (1) {
        lv_timer_periodic_handler();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* MQTT 周期上报任务：每 30 秒上报一次设备数据。
 * 为什么不能只上报一次：MY_MQTT_Init 只是异步"发起连接"，MQTT 真正上线要等
 * CONNACK 往返（约 1~3 秒），在那之前 MY_MQTT_report() 会因未连接而丢弃数据。
 * 周期上报保证连接建立后数据一定能到达平台（也符合接真实传感器后的上报方式）。
 * 为什么 30 秒而不是更短：ESP32 内部 RAM 有限，天气的 HTTPS 和 MQTT 会争抢连续
 * 内存；上报越频繁，内存分配/释放碎片化越严重，越容易导致天气的 TLS 建连失败。 */
#define MQTT_REPORT_PERIOD_MS   30000

static const char *TAG = "app_main";

static void mqtt_report_task(void *arg)
{
    /* OTA 指令集的初始值。若想与云端下发的数据保持同步，可在这里通过
     * MY_MQTT_get_cloud_data() 读取最新下发值再上报。 */
    device_data_t d = {
        .cmd              = "idle",
        .firmware_version = "1.0.0",   /* 和你的版本管理对上 */
        .force            = false,
        .sha256           = "",
        .size             = 0,
        .url              = "",
    };

    while (1) {
        ESP_LOGI(TAG, "heap free=%u min=%u",
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT));
        if (MY_MQTT_is_connected()) {
            MY_MQTT_report(&d);

            /* 查看云端最近一次下发的 OTA 指令（用于验证下行是否收到） */
            device_data_t cloud;
            if (MY_MQTT_get_cloud_data(&cloud)) {
                ESP_LOGI(TAG, "cloud cmd: cmd=%s fw=%s force=%d size=%d url=%s",
                         cloud.cmd, cloud.firmware_version,
                         (int)cloud.force, (int)cloud.size, cloud.url);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MQTT_REPORT_PERIOD_MS));
    }
}

/* APP代码部分（生成bin文件） */

// void app_main(void)
// {
//     /* 初始化屏幕 + 背光 + 触摸 + LVGL 显示/输入设备 */
//     lvgl_port_init();
//     WIFI_Task();
//     REAL_TIME_Init();
//     MY_WEATHER_Init();
//     MY_MQTT_Init();
//     xTaskCreate(mqtt_report_task, "mqtt_report", 4096, NULL, 5, NULL);
//     xTaskCreatePinnedToCore(lvgl_task, "lvgl", LVGL_TASK_STACK_SIZE, NULL, 5, NULL, 0);
// }

/* OTA基础代码 */
void app_main(void)
{
    WIFI_Task();
    // MY_MQTT_Init();
    github_ota_get(OTA_FW_URL);
}
