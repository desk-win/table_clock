#ifndef __MY_MQTT_H
#define __MY_MQTT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- OneNET Studio 产品接入信息 ---- */
#define ONE_NET_PRODUCT_ID     "3mgtfofxuY"
#define ONE_NET_DEVICE_NAME    "table_clock"

/* 登录 token（在 OneNET 平台/Token 工具生成，有效期至 2030-12-24）。
 * 到期后需在平台重新生成并替换此字符串；token 是固定的，断电重启不会变。 */
#define ONE_NET_TOKEN \
    "version=2018-10-31&res=products%2F3mgtfofxuY%2Fdevices%2Ftable_clock" \
    "&et=1924358400&method=sha256&sign=ml9qzVNpDsJAGKx1wNL27HGHj%2F0PkmvSVigSLvvx1%2Bk%3D"

/* ---- 上报/下发的属性标识符（必须与平台物模型里定义的一致，大小写敏感） ---- */
#define PROP_CMD               "cmd"
#define PROP_FIRMWARE_VERSION  "firmware_version"
#define PROP_FORCE             "force"
#define PROP_SHA256            "sha256"
#define PROP_SIZE              "size"
#define PROP_URL               "url"

/* 一条要上报/接收的数据：调用 MY_MQTT_report() / MY_MQTT_get_cloud_data() 时使用。
 * 字段为 OTA 指令集，与平台物模型一一对应。字符串用定长数组存储，保证
 * 接收下发后指向模块内部缓冲，可安全持久保存。 */
typedef struct {
    char    cmd[16];             /* 命令，如 "upgrade"  */
    char    firmware_version[32];/* 固件版本，如 "1.0.0" */
    bool    force;               /* 是否强制升级 */
    char    sha256[65];          /* 固件 SHA-256（64 字符十六进制 + '\0'） */
    int32_t size;                /* 固件大小（字节） */
    char    url[160];            /* 固件下载地址 */
} device_data_t;

/* s_cloud_data / s_has_cloud_data 已改为 my_mqtt.c 内部 static，
 * 跨任务读取请走 MY_MQTT_get_cloud_data()（内部加锁），
 * 不要直接引用这两个变量，避免与 MQTT 事件回调并发读写。
 * s_connected 只是 volatile bool，单比特赋值可原子，保留给 OTA 任务判断。 */
extern volatile bool s_connected;

/* 初始化 MQTT 客户端并连接 OneNET（非阻塞，使用写死的 token 直连）。
 * 须在 WiFi 连接成功之后调用。esp-mqtt 会自动重连，重连成功后会自动
 * 重新订阅下行主题。 */
void MY_MQTT_Init(void);

/* 上报一次数据（非阻塞，把报文交给 MQTT 任务后立即返回）。
 * 返回 true 表示报文已入队发布。未连接时返回 false。 */
bool MY_MQTT_report(const device_data_t *d);

/* 取云端最近一次下发的属性设置（thing/property/set）。
 * 返回 true 表示收到过有效数据。字符串字段已在模块内部缓冲复制，可直接使用。
 * 注意：结构体内只有云端实际下发过的字段被更新，其余保持默认值。 */
bool MY_MQTT_get_cloud_data(device_data_t *d);


#ifdef __cplusplus
}
#endif

#endif /* __MY_MQTT_H */
