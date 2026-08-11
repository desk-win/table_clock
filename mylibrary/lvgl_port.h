#ifndef __LVGL_PORT_H
#define __LVGL_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化屏+背光+触摸+LVGL 显示与输入设备，之后即可用 lvgl API 建 UI */
void lvgl_port_init(void);

#ifdef __cplusplus
}
#endif

#endif
