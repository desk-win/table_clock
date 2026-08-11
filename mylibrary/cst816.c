#include "cst816.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define I2C_MASTER_PORT     I2C_NUM_0     /* 触摸屏挂载的I2C端口 */
#define I2C_MASTER_FREQ     (400 * 1000)  /* I2C时钟频率 */
#define I2C_TIMEOUT_MS      100           /* I2C传输超时 */

static const char *TAG = "cst816";

static i2c_master_bus_handle_t i2c_bus = NULL;   /* I2C总线句柄 */
static i2c_master_dev_handle_t i2c_dev = NULL;   /* 触摸屏设备句柄 */

/** 写一个寄存器
 * @param reg:寄存器地址
 * @param val:写入值
 * @return ESP_OK:成功
*/
static esp_err_t cst816_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(i2c_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

/** 从 reg 地址开始连续读取 len 个字节
 * @param reg:起始寄存器地址
 * @param data:读取缓冲区
 * @param len:读取字节数
 * @return ESP_OK:成功
*/
static esp_err_t cst816_read_regs(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(i2c_dev, &reg, 1, data, len, I2C_TIMEOUT_MS);
}

/** 硬件复位：RST 拉低再拉高 */
static void cst816_reset(void)
{
    gpio_set_level(TP_RST_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(TP_RST_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

/** 初始化CST816触摸屏 */
void cst816_init(void)
{
    /* 1. 配置复位引脚为输出 */
    gpio_config_t rst_gpio_cfg = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE,
        .pin_bit_mask = (1ULL << TP_RST_PIN),
    };
    gpio_config(&rst_gpio_cfg);

    /* 2. 配置INT引脚为输入+上拉（芯片INT为开漏输出，低电平表示有触摸） */
    gpio_config_t int_gpio_cfg = {
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .intr_type = GPIO_INTR_DISABLE,
        .pin_bit_mask = (1ULL << TP_INT_PIN),
    };
    gpio_config(&int_gpio_cfg);

    /* 3. 硬件复位 */
    cst816_reset();

    /* 4. 初始化I2C主机总线 */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_MASTER_PORT,
        .sda_io_num = TP_SDA_PIN,
        .scl_io_num = TP_SCL_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &i2c_bus));

    /* 5. 挂载触摸屏设备，7位地址 0x15 */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = Device_Addr,
        .scl_speed_hz = I2C_MASTER_FREQ,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus, &dev_cfg, &i2c_dev));

    /* 6. 读取芯片ID校验（CST816S应为0xB5） */
    uint8_t chip_id = 0;
    if (cst816_read_regs(ChipID, &chip_id, 1) == ESP_OK) {
        ESP_LOGI(TAG, "chip id: 0x%02X", chip_id);
        if (chip_id != 0xB5)
            ESP_LOGW(TAG, "unexpected chip id, maybe not CST816S");
    } else {
        ESP_LOGE(TAG, "read chip id failed");
    }

    /* 7. 写入初始化寄存器序列 */
    cst816_write_reg(SleepMode, 0x00);       /* 唤醒芯片 */
    vTaskDelay(pdMS_TO_TICKS(10));
    cst816_write_reg(IrqCtl, 0x41);          /* 使能触摸中断 */
    cst816_write_reg(LpScanFreq, 0x01);      /* 低功耗扫描频率 */
    cst816_write_reg(LpScanTH, 0x04);        /* 长按扫描阈值 */
    cst816_write_reg(LpScanWin, 0x05);       /* 长按扫描窗口 */
    cst816_write_reg(LpScanIdac, 0x02);      /* 长按扫描电流 */
    cst816_write_reg(IrqPluseWidth, 0x01);   /* 中断脉冲宽度 */
    cst816_write_reg(NorScanPer, 0x01);      /* 正常扫描周期 */
    cst816_write_reg(LpAutoWakeTime, 0x0A);  /* 低功耗自动唤醒时间 */
    cst816_write_reg(LongPressTime, 0x20);   /* 长按时间 */
    cst816_write_reg(MotionMask, 0x01);      /* 使能运动检测 */
    cst816_write_reg(DisAutoSleep, 0x01);    /* 关闭自动休眠，保证轮询一直有效 */

    ESP_LOGI(TAG, "init ok");
}

/** 获取触摸坐标
 * @param x:指向X坐标（0~239）
 * @param y:指向Y坐标（0~239）
 * @return true:有触摸；false:无触摸或读取失败
*/
bool cst816_get_touch(uint16_t *x, uint16_t *y)
{
    if (i2c_dev == NULL)
        return false;

    /* 从0x01(GestureID)开始连读6字节：
     * [0]手势  [1]手指数  [2]X高  [3]X低  [4]Y高  [5]Y低 */
    uint8_t data[6];
    if (cst816_read_regs(GestureID, data, sizeof(data)) != ESP_OK)
        return false;

    if (data[1] == 0)      /* 手指数寄存器为0表示无触摸 */
        return false;

    /* 坐标12位：高8位寄存器的低4位是高字节，低寄存器为低字节 */
    *x = ((uint16_t)(data[2] & 0x0F) << 8) | data[3];
    *y = ((uint16_t)(data[4] & 0x0F) << 8) | data[5];

    return true;
}
