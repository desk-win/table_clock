#ifndef __CONFIG_PORTAL_H
#define __CONFIG_PORTAL_H

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 启动配网服务（HTTP 服务器 + 捕获门户 DNS 服务器）。
 * 非阻塞：服务器各自跑在自己的任务里。
 * 前提：softAP 已启动（wifi_init_softap()），AP IP 为 192.168.4.1。 */
esp_err_t portal_start(void);

/* 阻塞直到配网页成功提交（POST handler 保存配置后内部通知） */
void portal_wait_done(void);

/* 阻塞直到配网页提交，或超过 timeout_ms 毫秒。
 * 返回 true 表示用户已提交新配置（config_store 已更新）；
 * 返回 false 表示超时。配网期间可用来周期性检测"是否有人配完"，
 * 超时则先去尝试别的动作（如自动重连已保存的路由器）。 */
bool portal_wait_done_timeout(uint32_t timeout_ms);

/* 停止配网服务，释放资源。配网完成后调用。 */
void portal_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* __CONFIG_PORTAL_H */
