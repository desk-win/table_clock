#ifndef __DEVICE_MONITOR_H
#define __DEVICE_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVICE_NAME_MAX  24
#define DEVICE_HOST_MAX  40

/* 一台被监控设备。前面是"配置"（在 device_monitor.c 的 s_devices[] 里填），
 * 后面几个是"运行期状态"（由探测任务更新，外部只读）。
 *
 * 判定"在线" = ICMP ping 收到回包。注意：
 *   - Windows 电脑默认防火墙屏蔽 ICMP 回显，会误判离线，
 *     需在防火墙放行"回显请求 (ICMPv4-In)"；
 *   - 路由器 / Linux / 手机（亮屏联网时）默认都会回 ICMP。 */
typedef struct {
    /* ---- 配置 ---- */
    char     name[DEVICE_NAME_MAX];    /* 显示名，如 "路由器" / "书房电脑" / "我的手机" */
    char     host[DEVICE_HOST_MAX];    /* IP（推荐）或域名 */
    uint32_t interval_s;               /* 探测周期（秒） */
    uint32_t timeout_ms;               /* 单次 ping 超时（毫秒），建议 1000 */
    uint8_t  fail_threshold;           /* 连续失败几次才算离线（防抖），建议 2~3 */
    bool     enabled;                  /* false 则跳过该设备 */

    /* ---- 运行期状态（只读） ---- */
    bool     online;                   /* 最近判定：是否在线 */
    int32_t  last_latency_ms;          /* 最近一次成功 ping 的 RTT(ms)，离线为 -1 */
    uint32_t fail_count;               /* 当前连续失败次数 */
    uint32_t success_count;            /* 累计成功次数 */
    uint32_t last_probe_s;             /* 上次探测时刻(s)，任务调度内部用 */
} device_t;

typedef struct{
    bool computer_state;
    bool phone_state;
    bool router_state;
} device_state;

extern device_state device_st;

/* 启动设备监控任务（非阻塞）。任务内部会先等 STA 拿到 IP 再开始探测，
 * 不依赖 WiFi 已连上（WIFI_Task 是非阻塞的），随时可安全调用。 */
void device_monitor_init(void);

/* 配置表中设备个数 */
int device_monitor_count(void);

/* 线程安全地取第 idx 个设备的当前快照。idx 越界返回 false。 */
bool device_monitor_get(int idx, device_t *out);

#ifdef __cplusplus
}
#endif

#endif /* __DEVICE_MONITOR_H */
