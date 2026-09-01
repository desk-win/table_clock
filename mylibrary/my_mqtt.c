#include "my_mqtt.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "my_mqtt";

/* OneNET Studio MQTT 接入（新版平台，地址与老平台的 mqtts.heclouds.com 不同）：
 * 明文 studio-mqtt.heclouds.com:1883；TLS 时用 mqtt://studio-mqtts.heclouds.com:8883
 * 并在客户端配置里加 .broker.verification.crt_bundle_attach = esp_crt_bundle_attach */
#define MQTT_BROKER_URI      "mqtt://studio-mqtt.heclouds.com:1883"
#define MQTT_KEEPALIVE_S     120

/* 收发主题（$sys/{产品ID}/{设备名}/...） */
static char s_topic_post[96];        /* 上报属性：   thing/property/post */
static char s_topic_post_reply[96];  /* 上报应答：   thing/property/post/reply（诊断用） */
static char s_topic_set[96];         /* 下行属性设置：thing/property/set */
static char s_topic_set_reply[96];   /* 下行应答：   thing/property/set_reply */

static esp_mqtt_client_handle_t s_client = NULL;
volatile bool s_connected = false;               // 当连接上云平台的时候为true

/* 云端最近一次下发的属性设置缓存。
 * 由 MQTT 事件回调写入、github_ota_check_task 经 MY_MQTT_get_cloud_data() 读取，
 * 两者用 s_data_mutex 互斥，避免读到半写状态。 */
static device_data_t s_cloud_data;               // 存放下发数据
static volatile bool s_has_cloud_data = false;   // 是否有消息的标志位
static SemaphoreHandle_t s_data_mutex = NULL;    // 保护 s_cloud_data 的互斥锁

/* 上报报文的 id 自增计数（OneNET 要求每次上报 id 不重复） */
static uint32_t s_msg_id = 0;

/* 拼好三个主题字符串（依赖 ONE_NET_PRODUCT_ID / ONE_NET_DEVICE_NAME） */
static void mqtt_topics_init(void)
{
    /* 注意 OneNET Studio 官方主题命名不一致：post 的响应用斜杠 post/reply，
     * 而 set 的响应用下划线 set_reply。均为官方格式，不能互相套用。 */
    snprintf(s_topic_post, sizeof(s_topic_post),
             "$sys/%s/%s/thing/property/post",
             ONE_NET_PRODUCT_ID, ONE_NET_DEVICE_NAME);
    snprintf(s_topic_post_reply, sizeof(s_topic_post_reply),
             "$sys/%s/%s/thing/property/post/reply",
             ONE_NET_PRODUCT_ID, ONE_NET_DEVICE_NAME);
    snprintf(s_topic_set, sizeof(s_topic_set),
             "$sys/%s/%s/thing/property/set",
             ONE_NET_PRODUCT_ID, ONE_NET_DEVICE_NAME);
    snprintf(s_topic_set_reply, sizeof(s_topic_set_reply),
             "$sys/%s/%s/thing/property/set_reply",
             ONE_NET_PRODUCT_ID, ONE_NET_DEVICE_NAME);
}

/* 处理从云平台下发的数据的函数。
 * 报文：{"id":"...","version":"1.0","params":{"cmd":{"value":"upgrade"}, ...}}
 * 把 params 里出现的属性匹配到缓存，再回发 set_reply 应答。 */
static void handle_property_set(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (root == NULL) {
        ESP_LOGW(TAG, "property/set parse failed");
        return;
    }

    cJSON *id     = cJSON_GetObjectItem(root, "id");
    cJSON *params = cJSON_GetObjectItem(root, "params");
    if (!cJSON_IsString(id) || !cJSON_IsObject(params)) {
        ESP_LOGW(TAG, "property/set unexpected format");
        cJSON_Delete(root);
        return;
    }

    /* 逐个匹配可写的属性，忽略物模型里没有的 key。
     * 兼容两种下发格式：嵌套 {"属性": {"value": x}} 与扁平 {"属性": x}。
     * 整个写过程加锁：s_cloud_data 会被 OTA 任务经 MY_MQTT_get_cloud_data() 读取。
     * 锁可能为 NULL（创建失败时），空指针不可传给 xSemaphoreTake，需判空。 */
    bool have_lock = (s_data_mutex != NULL);
    if (have_lock) {
        xSemaphoreTake(s_data_mutex, portMAX_DELAY);
    }
    for (cJSON *it = params->child; it; it = it->next) {
        if (it->string == NULL) {
            continue;
        }
        cJSON *val = it;
        if (cJSON_IsObject(it)) {
            cJSON *v = cJSON_GetObjectItem(it, "value");
            if (v) {
                val = v;
            }
        }
        /* 字符串属性：截断后存入结构体数组（超出定长会被截断，避免越界） */
        if (strcmp(it->string, PROP_CMD) == 0 && cJSON_IsString(val)) {
            snprintf(s_cloud_data.cmd, sizeof(s_cloud_data.cmd), "%s", val->valuestring);
        } else if (strcmp(it->string, PROP_FIRMWARE_VERSION) == 0 && cJSON_IsString(val)) {
            snprintf(s_cloud_data.firmware_version, sizeof(s_cloud_data.firmware_version),
                     "%s", val->valuestring);
        } else if (strcmp(it->string, PROP_FORCE) == 0 && cJSON_IsBool(val)) {
            s_cloud_data.force = cJSON_IsTrue(val);
        } else if (strcmp(it->string, PROP_SHA256) == 0 && cJSON_IsString(val)) {
            snprintf(s_cloud_data.sha256, sizeof(s_cloud_data.sha256), "%s", val->valuestring);
        } else if (strcmp(it->string, PROP_SIZE) == 0 && cJSON_IsNumber(val)) {
            s_cloud_data.size = val->valueint;
        } else if (strcmp(it->string, PROP_URL) == 0 && cJSON_IsString(val)) {
            snprintf(s_cloud_data.url, sizeof(s_cloud_data.url), "%s", val->valuestring);
        } else {
            ESP_LOGW(TAG, "unknown property: %s", it->string);
        }
    }
    s_has_cloud_data = true;
    if (have_lock) {
        xSemaphoreGive(s_data_mutex);
    }

    /* 应答：原样带回应答码 200 */
    char reply[96];
    snprintf(reply, sizeof(reply),
             "{\"id\":\"%s\",\"code\":200,\"msg\":\"ok\",\"data\":{}}",
             id->valuestring);
    esp_mqtt_client_publish(s_client, s_topic_set_reply, reply, 0, 0, 0);

    ESP_LOGI(TAG, "property/set handled: cmd=%s fw=%s force=%d size=%d url=%s",
             s_cloud_data.cmd, s_cloud_data.firmware_version,
             (int)s_cloud_data.force, (int)s_cloud_data.size, s_cloud_data.url);
    cJSON_Delete(root);
}

/* 处理上报应答 thing/property/post/reply：code=200 表示平台已接收。
 * 非 200 说明某个属性被拒（msg 会指出原因），用于联调时确认数据是否真的到了平台。 */
static void handle_post_reply(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (root == NULL) {
        ESP_LOGW(TAG, "post/reply parse failed: %.*s", len, data);
        return;
    }

    cJSON *code = cJSON_GetObjectItem(root, "code");
    cJSON *msg  = cJSON_GetObjectItem(root, "msg");
    if (cJSON_IsNumber(code)) {
        if (code->valueint == 200) {
            ESP_LOGI(TAG, "平台已接收上报 (code=200)");
        } else {
            ESP_LOGW(TAG, "平台拒绝上报 code=%d msg=%s",
                     code->valueint,
                     cJSON_IsString(msg) ? msg->valuestring : "?");
        }
    } else {
        ESP_LOGW(TAG, "post/reply unexpected: %.*s", len, data);
    }
    cJSON_Delete(root);
}

/* MQTT 事件回调：连接成功时订阅下行主题；收到消息时按主题分发 */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
    {
        s_connected = true;
        ESP_LOGI(TAG, "connected to OneNET");
        /* QoS 1 订阅：set（下行命令）+ post/reply（上报应答）。
         * msg_id 在 MQTT_EVENT_SUBSCRIBED 里会回报，用来核对每个订阅是否成功 */
        int sub_set    = esp_mqtt_client_subscribe(s_client, s_topic_set, 1);
        int sub_reply  = esp_mqtt_client_subscribe(s_client, s_topic_post_reply, 1);
        ESP_LOGI(TAG, "subscribe: set msg_id=%d, post_reply msg_id=%d", sub_set, sub_reply);
        break;
    }

    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGI(TAG, "subscribe ack, msg_id=%d", event->msg_id);
        break;

    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "disconnected, esp-mqtt will retry");
        break;

    case MQTT_EVENT_DATA:
        ESP_LOGI(TAG, "recv topic:%.*s len:%d", event->topic_len, event->topic,
                 event->data_len);
        /* 区分下行属性设置与上报应答 */
        if (event->topic_len == (int)strlen(s_topic_set) &&
            memcmp(event->topic, s_topic_set, event->topic_len) == 0) {
            handle_property_set(event->data, event->data_len);
        } else if (event->topic_len == (int)strlen(s_topic_post_reply) &&
                   memcmp(event->topic, s_topic_post_reply, event->topic_len) == 0) {
            handle_post_reply(event->data, event->data_len);
        } else {
            ESP_LOGI(TAG, "recv data:%.*s", event->data_len, event->data);
        }
        break;

    case MQTT_EVENT_ERROR:
    {
        /* 给出可读的连接拒绝原因，比默认日志更直接 */
        esp_mqtt_error_codes_t *err = event->error_handle;
        if (err && err->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
            switch (err->connect_return_code) {
            case MQTT_CONNECTION_REFUSE_BAD_USERNAME:
                ESP_LOGE(TAG, "拒绝连接：用户名或密码错误（token 错误或已过期，请核对 ONE_NET_TOKEN）");
                break;
            case MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED:
                ESP_LOGE(TAG, "拒绝连接：未授权（产品ID/设备名与平台不匹配）");
                break;
            case MQTT_CONNECTION_REFUSE_ID_REJECTED:
                ESP_LOGE(TAG, "拒绝连接：client_id 被拒（设备名与平台不一致）");
                break;
            case MQTT_CONNECTION_REFUSE_SERVER_UNAVAILABLE:
                ESP_LOGE(TAG, "拒绝连接：服务器不可用");
                break;
            default:
                ESP_LOGE(TAG, "拒绝连接：返回码 %d", err->connect_return_code);
                break;
            }
        } else {
            ESP_LOGE(TAG, "mqtt error");
        }
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* 对外接口                                                             */
/* ------------------------------------------------------------------ */

void MY_MQTT_Init(void)
{
    mqtt_topics_init();

    if (s_data_mutex == NULL) {
        s_data_mutex = xSemaphoreCreateMutex();
        if (s_data_mutex == NULL) {
            ESP_LOGE(TAG, "data mutex create failed");
        }
    }

    /* username=产品ID，password=token，client_id=设备名 */
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = MQTT_BROKER_URI,
        .credentials.username = ONE_NET_PRODUCT_ID,
        .credentials.client_id = ONE_NET_DEVICE_NAME,
        .credentials.authentication.password = ONE_NET_TOKEN,
        .session.keepalive = MQTT_KEEPALIVE_S,
    };

    s_client = esp_mqtt_client_init(&cfg);
    if (s_client == NULL) {
        ESP_LOGE(TAG, "mqtt client init failed");
        return;
    }
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_client);

    ESP_LOGI(TAG, "MY_MQTT_Init done, connecting...");
}

bool MY_MQTT_report(const device_data_t *d)
{
    if (d == NULL || s_client == NULL || !s_connected) {
        ESP_LOGW(TAG, "report dropped: mqtt not connected");
        return false;
    }

    char id[16];
    snprintf(id, sizeof(id), "%lu", (unsigned long)++s_msg_id);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "id", id);
    cJSON_AddStringToObject(root, "version", "1.0");
    cJSON *params = cJSON_AddObjectToObject(root, "params");

    /* OneNET Studio 的 OneJSON 格式硬性要求：params 里每个属性必须是
     * {"属性标识符": {"value": 值}} 嵌套对象。扁平格式 {"属性标识符": 值}
     * 会被平台拒绝（code=2402 request format error）。time 可选，不传则
     * 平台自动记录上报时间。属性顺序与物模型定义顺序一致。 */
    cJSON *pv = NULL;

    pv = cJSON_AddObjectToObject(params, PROP_CMD);
    cJSON_AddStringToObject(pv, "value", d->cmd);

    pv = cJSON_AddObjectToObject(params, PROP_FIRMWARE_VERSION);
    cJSON_AddStringToObject(pv, "value", d->firmware_version);

    pv = cJSON_AddObjectToObject(params, PROP_FORCE);
    cJSON_AddBoolToObject(pv, "value", d->force);

    pv = cJSON_AddObjectToObject(params, PROP_SHA256);
    cJSON_AddStringToObject(pv, "value", d->sha256);

    pv = cJSON_AddObjectToObject(params, PROP_SIZE);
    cJSON_AddNumberToObject(pv, "value", d->size);

    pv = cJSON_AddObjectToObject(params, PROP_URL);
    cJSON_AddStringToObject(pv, "value", d->url);

    char *payload = cJSON_PrintUnformatted(root);
    if (payload == NULL) {
        cJSON_Delete(root);
        return false;
    }
    ESP_LOGI(TAG, "post: %s", payload);

    /* QoS 1 发布（保证投递）。返回值 msg_id < 0 表示 publish 失败，数据没出设备 */
    int msg_id = esp_mqtt_client_publish(s_client, s_topic_post, payload, 0, 1, 0);
    if (msg_id < 0) {
        ESP_LOGW(TAG, "publish FAILED, ret=%d", msg_id);
    } else {
        ESP_LOGI(TAG, "publish ok, msg_id=%d", msg_id);
    }

    cJSON_free(payload);
    cJSON_Delete(root);
    return msg_id >= 0;
}

bool MY_MQTT_get_cloud_data(device_data_t *d)
{
    if (d == NULL || s_data_mutex == NULL) {
        return false;
    }
    /* 锁内取快照并消费标志位，避免与 MQTT 事件回调并发读到半写状态；
     * 返回 true 表示取到一次新的下发数据 */
    bool got = false;
    xSemaphoreTake(s_data_mutex, portMAX_DELAY);
    if (s_has_cloud_data) {
        *d = s_cloud_data;
        s_has_cloud_data = false;
        got = true;
    }
    xSemaphoreGive(s_data_mutex);
    return got;
}

