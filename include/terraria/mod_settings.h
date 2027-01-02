#ifndef TEFKERNEL_MOD_SETTINGS_H
#define TEFKERNEL_MOD_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include "../tef_api.h"

/* choices 按 min..max 对应本地化键；无 choices 的项目支持数字输入。
 * 分类页可用 min=max=step=0 且 choices=NULL 表示操作按钮，点击调用 set(index, 0)。 */
typedef struct {
    const char *label;
    int min, max, step;
    const char *const *choices;
} terraria_mod_setting_t;

typedef struct {
    const char *title;
    const terraria_mod_setting_t *settings;
    size_t count;
    int (*get)(size_t index);
    bool (*set)(size_t index, int value);
    bool (*editable)(size_t index);
} terraria_mod_settings_t;

enum { TERRARIA_MOD_SETTINGS_MAX_PAGES = 128, TERRARIA_MOD_SETTINGS_MAX_ROWS = 128 };

/* PC 与 PE 共用。请在游戏线程注册，卸载前注销；注册期间保持描述及回调有效。 */
DEFINE_FUNCTION(bool, terraria_mod_settings_register_page, const terraria_mod_settings_t *settings)
/* 同一group指针的分类共享一个入口，title为入口名，settings->title为分类名。
 * group须非空且在注册期间保持唯一、有效。分类仍按页面逐个注销。 */
DEFINE_FUNCTION(bool, terraria_mod_settings_register_category, const void *group, const char *title, const terraria_mod_settings_t *settings)
DEFINE_FUNCTION(void, terraria_mod_settings_unregister_page, const terraria_mod_settings_t *settings)

#endif
