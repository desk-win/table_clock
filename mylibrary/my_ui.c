#include "my_ui.h"


lv_obj_t *start_box;            // 起始界面
lv_obj_t *setting_box;          // 设置界面


void create_setting_menu(void);

static void start_to_setting_event(lv_event_t *b){
    // 获取事件触发的类型
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏开始界面
        lv_obj_add_flag(start_box, LV_OBJ_FLAG_HIDDEN);
        if (setting_box == NULL) {              // 如果按键是第一次被按下
            create_setting_menu();
        } else {
            // 后面就不用重新创建，直接取消隐藏就行了
            lv_obj_clear_flag(setting_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void setting_to_start_event(lv_event_t *b){
    lv_event_code_t code = lv_event_get_code(b);
    if(code == LV_EVENT_CLICKED){
        // 隐藏设置界面，重新加载开始界面
        lv_obj_add_flag(setting_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(start_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_button_icon(lv_obj_t *btn, const char *path)
{
    lv_obj_t *img = lv_image_create(btn);
    lv_image_set_src(img, path);      /* 例如 "A:/icons/setting.bin" */
    lv_obj_center(img);
}

void create_start_menu(void){
    // 在当前界面上设置开始界面容器
    start_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(start_box, 240, 284);
    /* 天气按键 */
    lv_obj_t *weather_button = lv_button_create(start_box);
    lv_obj_set_size(weather_button, 60, 60);
    set_button_icon(weather_button, "A:/icons/weather.bin");
    /* 时钟按键 */
    lv_obj_t *clock_button = lv_button_create(start_box);
    lv_obj_set_size(clock_button, 60, 60);
    lv_obj_set_pos(clock_button, 75, 0);
    set_button_icon(clock_button, "A:/icons/clock.bin");
    /* 设置按键 */
    lv_obj_t *setting_button = lv_button_create(start_box);
    lv_obj_set_size(setting_button, 60, 60);
    lv_obj_set_pos(setting_button, 150, 0);
    set_button_icon(setting_button, "A:/icons/setting.bin");
    // 设置按键绑定回调函数
    lv_obj_add_event_cb(setting_button, start_to_setting_event, LV_EVENT_CLICKED, NULL);
}

void create_setting_menu(void){
    // 在当前界面上设置设置界面容器
    setting_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(setting_box, 240, 284);

    // 返回主菜单按键
    lv_obj_t *back_button = lv_button_create(setting_box);

    lv_obj_t *label1 = lv_label_create(back_button);
    lv_label_set_text(label1, "back");
    lv_obj_add_event_cb(back_button, setting_to_start_event, LV_EVENT_CLICKED, NULL);
}
