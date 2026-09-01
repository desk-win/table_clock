#include "lvgl_port.h"
#include "st7789.h"
#include "cst816.h"
#include "lvgl.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include <assert.h>

#define LCD_H_RES   240     /* 与 st7789.h 一致 */
#define LCD_V_RES   284
/* 全屏缓冲（一帧 RGB565）。缓冲能装下整屏时，LVGL 整帧只渲染+刷屏一次，
 * 页面切换就不再是分段（原来 40 行一段）刷出，而是平滑整屏更新，没有“窗帘”刷新感。 */
#define BUF_SIZE    (LCD_H_RES * LCD_V_RES * 2)

static lv_display_t *disp;

/** LVGL 节拍源：直接拿 esp_timer 毫秒，无需手动 lv_tick_inc */
static uint32_t tick_get_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/** flush 回调：px_map 是 RGB565；st7789_flush 的 x2/y2 是开区间，要 +1。
 *  注意这里不能调 lv_display_flush_ready()：st7789_flush 是异步 DMA 入队，
 *  缓冲要等 SPI 真正传完才能复用，否则 DMA 未完成就释放会造成撕裂。
 *  释放时机放在 st7789 的传输完成回调里（flush_ready_cb）。 */
static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    st7789_flush(area->x1, area->x2 + 1, area->y1, area->y2 + 1, px_map);
}

/** SPI DMA 把一帧数据真正发完后的回调（ISR 上下文）。
 *  只清 LVGL 的 flushing 标志（volatile，官方就是设计成可从 ISR 清）。
 *  主线程用 LVGL 内置的 while(flushing) 自旋等待，不会阻塞任务、不会触发 WDT。 */
static void flush_ready_cb(void)
{
    lv_display_flush_ready(disp);
}

/** 触摸读回调：指针设备 */
static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    uint16_t x, y;
    if (cst816_get_touch(&x, &y)) {
        /* Y 轴镜像：触摸芯片的 y 方向与屏幕相反（按钮在屏下方，但按屏上方才触发）。
         * X 方向实测正确，不需要变换。若出现比例/范围不对（屏高284 vs 芯片范围0~239），
         * 可改成线性缩放：data->point.y = (uint16_t)((LCD_V_RES - 1 - y) * LCD_V_RES / 240.0f); */
        data->point.x = x;
        data->point.y = LCD_V_RES - 1 - y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void lvgl_port_init(void)
{
    st7789_init();
    st7789_background(0);            /* 本板背光低电平点亮 */
    cst816_init();                   /* 触摸屏 I2C 初始化，必须调用否则读坐标永远失败 */

    /* SPI DMA 传输完成后才告知 LVGL 该缓冲可复用（避免撕裂） */
    st7789_set_flush_done_cb(flush_ready_cb);

    lv_init();
    lv_tick_set_cb(tick_get_ms);

    /* 全屏双缓冲：LVGL 渲染一帧的同时 SPI 传输另一帧。
     * 缓冲很大（2×133KB），放 PSRAM（板上 8MB），内部 SRAM 留给系统。
     * 注意：PSRAM 不是 DMA 内存，旧版 SPI 驱动会对每块数据在内部 RAM 里现拷贝一份 DMA 暂存。
     * st7789.c 的 max_transfer_sz 已调小到 ~4KB 来约束暂存峰值，二者必须配套，
     * 否则整帧传输会同时钉住约 200KB 内部内存导致入队失败、LVGL 卡死。 */
    static uint8_t *buf1, *buf2;
    buf1 = heap_caps_aligned_alloc(64, BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    buf2 = heap_caps_aligned_alloc(64, BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(buf1 != NULL && buf2 != NULL);
    disp = lv_display_create(LCD_H_RES, LCD_V_RES);
    lv_display_set_buffers(disp, buf1, buf2, BUF_SIZE, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush_cb);
    /* 不设 flush_wait_cb：用 LVGL 内置 while(flushing) 自旋，
     * flushing 由 ISR 的 flush_ready_cb 清掉，主线程不阻塞、不会 WDT 重启 */

    /* 注册指针输入设备 */
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read_cb);
}
