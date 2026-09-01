#include "st7789.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_ops.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_err.h"

#define LCD_SPI_HOST    SPI2_HOST
#define LCD_WIDTH       240
#define LCD_HEIGHT      284   /* 1.83寸 240x284 */

/* ST7789的GRAM是240x320，小于320高的屏需要垂直偏移
 * 1.83寸240x284：大多数模块可见区从GRAM第0行开始(offset=0)；
 * 若画面上下整体偏移，把LCD_OFFSET_Y改为(320-284)/2=18测试 */
#define LCD_OFFSET_X    0
#define LCD_OFFSET_Y    0

/* 固定引脚定义 */
#define PIN_CS      GPIO_NUM_12   /* 片选 */
#define PIN_DC      GPIO_NUM_13   /* 命令/数据 */
#define PIN_SCK     GPIO_NUM_11   /* 时钟 */
#define PIN_MOSI    GPIO_NUM_10   /* 数据 */
#define PIN_RST     GPIO_NUM_9    /* 复位 */
#define PIN_BL      GPIO_NUM_14   /* 背光 */

#define LCD_SPI_FREQ (80 * 1000 * 1000)     /* SPI时钟，可调(80MHz刷新更快；若花屏/噪点退回40MHz) */
#define LCD_SPI_MODE 0                      /* SPI模式 */

static const char *TAG = "st7789";

/* lcd操作句柄 */
static esp_lcd_panel_io_handle_t lcd_io_handle = NULL;

/* 颜色数据 DMA 传输完成回调（由 lvgl_port 注册，用于释放 LVGL 渲染缓冲） */
static st7789_flush_done_cb_t s_flush_done_cb = NULL;

/** esp_lcd 的 on_color_trans_done 桥接：DMA 发完一帧颜色数据后调用（ISR 上下文） */
static bool st7789_trans_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    if (s_flush_done_cb)
        s_flush_done_cb();
    return false;
}

void st7789_set_flush_done_cb(st7789_flush_done_cb_t cb)
{
    s_flush_done_cb = cb;
}


void st7789_init(void){
    /* 初始化SPI */
    spi_bus_config_t buscfg = {
        .sclk_io_num = PIN_SCK,                                 /* SCLK引脚 */
        .mosi_io_num = PIN_MOSI,                                /* MOSI引脚 */
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .flags = SPICOMMON_BUSFLAG_MASTER,                      /* SPI主模式 */
        /* DMA 单次传输最大字节。注意：LVGL 缓冲在 PSRAM（非 DMA 内存），旧版 SPI 驱动
         * 会对每一块都在内部 RAM 里现分配一份 DMA 暂存再 memcpy。这个值决定每块暂存的大小，
         * 而 esp_lcd 最多同时排队 10 块——若块太大（如 20KB×10≈200KB）会把内部 DMA 内存
         * 耗尽，spi_device_queue_trans 入队失败，flush 完成回调不触发，LVGL 卡死。
         * 取 240*8*2=3840（驱动向上取整到 4092），峰值暂存仅 ~41KB，安全。 */
        .max_transfer_sz = LCD_WIDTH * 8 * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));

    /* 配置背光：LEDC PWM 输出，实现亮度调节（本板背光低电平点亮） */
    ledc_timer_config_t bl_timer_cfg = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,   /* 8bit 占空比 0~255 */
        .timer_num       = LEDC_TIMER_0,
        .freq_hz         = 5000,               /* 5kHz，避开可闻频段 */
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&bl_timer_cfg));

    ledc_channel_config_t bl_ch_cfg = {
        .gpio_num   = PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_0,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = LEDC_TIMER_0,
        .duty       = 0,                       /* duty=0 → 引脚常低，背光全亮 */
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&bl_ch_cfg));

    /* 配置复位GPIO */
    gpio_config_t rst_gpio_cfg = {
        .pull_up_en = GPIO_PULLUP_DISABLE,      /* 禁止上拉 */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,  /* 禁止下拉 */
        .mode = GPIO_MODE_OUTPUT,               /* 输出模式 */
        .intr_type = GPIO_INTR_DISABLE,         /* 禁止中断 */
        .pin_bit_mask = (1ULL << PIN_RST),      /* GPIO脚 */
    };
    gpio_config(&rst_gpio_cfg);

    /* 创建基于SPI的lcd操作句柄 */
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = PIN_DC,      /* DC引脚，低电平发送命令，高电平传输数据 */
        .cs_gpio_num = PIN_CS,      /* CS引脚 */
        .pclk_hz = LCD_SPI_FREQ,    /* SPI时钟频率 */
        .lcd_cmd_bits = 8,          /* 命令长度 */
        .lcd_param_bits = 8,        /* 参数长度 */
        .spi_mode = LCD_SPI_MODE,   /* SPI模式 */
        .trans_queue_depth = 10,    /* spi传输事务队列深度 */
        .on_color_trans_done = st7789_trans_done_cb,  /* DMA 发完一帧后回调，用于安全释放 LVGL 缓冲 */
        .flags = {
            .sio_mode = 0,          /* 通过一根数据线(MOSI)读写 */
        },
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_config, &lcd_io_handle));

    /* 硬件复位 */
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(20));

    /* 向LCD写入初始化命令 */
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_SWRESET, NULL, 0);     /* 软件复位 */
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_SLPOUT, NULL, 0);      /* 退出休眠模式 */
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_COLMOD, (uint8_t[]){0x55}, 1);  /* RGB565 */
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_INVON, NULL, 0);       /* 颜色翻转 */
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_NORON, NULL, 0);       /* 普通显示模式 */
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_MADCTL, (uint8_t[]){0x00}, 1); /* 不旋转 */
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_DISPON, NULL, 0);      /* 打开显示 */
    vTaskDelay(pdMS_TO_TICKS(300));

    ESP_LOGI(TAG, "st7789 init ok, mode=%d, freq=%dMHz", LCD_SPI_MODE, LCD_SPI_FREQ / 1000000);
}

/** st7789写入显示数据
 * @param x1,x2,y1,y2:显示区域
 * @return 无
*/
void st7789_flush(int x1,int x2,int y1,int y2,void *data)
{
    // 设置显示区域（加上GRAM偏移，适配小于320高的屏）
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_CASET, (uint8_t[]) {
        ((x1 + LCD_OFFSET_X) >> 8) & 0xFF,
        (x1 + LCD_OFFSET_X) & 0xFF,
        ((x2 - 1 + LCD_OFFSET_X) >> 8) & 0xFF,
        (x2 - 1 + LCD_OFFSET_X) & 0xFF,
    }, 4);
    esp_lcd_panel_io_tx_param(lcd_io_handle, LCD_CMD_RASET, (uint8_t[]) {
        ((y1 + LCD_OFFSET_Y) >> 8) & 0xFF,
        (y1 + LCD_OFFSET_Y) & 0xFF,
        ((y2 - 1 + LCD_OFFSET_Y) >> 8) & 0xFF,
        (y2 - 1 + LCD_OFFSET_Y) & 0xFF,
    }, 4);
    // 写入帧数据
    size_t len = (x2 - x1) * (y2 - y1) * 2;

    /* RGB565 字节序：LVGL 内存里是小端(低字节在前)，ST7789 走 SPI 要高字节在前。
     * 逐像素交换高低字节，否则红蓝互换、颜色错乱。
     * 这里原地修改的是 LVGL 渲染缓冲，但缓冲要等 DMA 传完(on_color_trans_done)才会被复用，安全。 */
    {
        uint8_t *p = (uint8_t *)data;
        for (size_t i = 0; i < len; i += 2) {
            uint8_t t = p[i];
            p[i] = p[i + 1];
            p[i + 1] = t;
        }
    }

    esp_lcd_panel_io_tx_color(lcd_io_handle, LCD_CMD_RAMWR, data, len);
}


/**
*   @brief 背光亮度调节
*   @param level 亮度 0~100%（100 = 最亮）
*   @note 本板背光低电平点亮，PWM 占空比与亮度反相：
*         level=100 → duty=0（引脚常低）；level=0 → duty=255（引脚常高熄灭）
*/
void st7789_backlight_set(uint8_t level)
{
    if (level > 100) {
        level = 100;
    }
    uint32_t duty = (100u - level) * 255u / 100u;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

/**
*   @brief 背光开关（兼容旧接口）：0=点亮(最亮)，1=熄灭
*/
void st7789_background(uint8_t button){
    st7789_backlight_set(button ? 0 : 100);
}
