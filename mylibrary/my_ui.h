#ifndef __MY_UI_H
#define __MY_UI_H

#include "lvgl_port.h"
#include "lvgl.h"


void create_start_menu(void);
void my_ui_backlight_restore(void);   /* 开机恢复上次保存的背光亮度（NVS 已初始化后调用） */


#endif
