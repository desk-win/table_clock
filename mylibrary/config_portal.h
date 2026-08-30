#ifndef __CONFIG_PORTAL_H
#define __CONFIG_PORTAL_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动配网服务（HTTP 服务器 + 捕获门户 DNS 服务器）。
 * 非阻塞：服务器各自跑在自己的任务里。
 * 前提：softAP 已启动（wifi_init_softap()），AP IP 为 192.168.4.1。 */
esp_err_t portal_start(void);

/* 阻塞直到配网页成功提交（POST handler 保存配置后内部通知） */
void portal_wait_done(void);

/* 停止配网服务，释放资源。配网完成后调用。 */
void portal_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* __CONFIG_PORTAL_H */
