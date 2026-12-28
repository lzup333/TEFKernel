/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_MOD_CONTROL_H
#define TEFKERNEL_MOD_CONTROL_H

#include "mod_content.h"
#include "../core/keybind_manager.h"
#include "../core/button_manager.h"

/* PC 使用默认键位，PE 使用私有目录下的 PNG 图标。 */
typedef struct {
    const char *id, *name, *default_key;
    const char *icon;
    bool hide_label;
    terraria_control_callback_t on_press, on_release;
    void *user;
} terraria_mod_control_config_t;

static inline bool terraria_mod_control_register(const terraria_mod_scope_t *scope,
                                                 const terraria_mod_control_config_t *config,
                                                 const char *resource_directory) {
    if (!scope || !config) return false;
#if defined(__ANDROID__)
    terraria_button_control_desc_t desc = {
        {*scope, config->id, config->name, NULL, !config->hide_label},
        config->on_press, config->on_release, config->user
    };
    if (!config->icon) return terraria_button_manager_register_control(&desc);
    if (!resource_directory) return false;
    char *path = terraria_mod_resource_path(resource_directory, config->icon);
    bool registered = path && terraria_button_manager_register_png(&desc, path);
    free(path);
    return registered;
#else
    (void)resource_directory;
    terraria_keybind_desc_t desc = {*scope, config->id, config->name, config->default_key,
        config->on_press, config->on_release, config->user, true};
    return terraria_keybind_manager_register(&desc);
#endif
}

static inline bool terraria_mod_control_unregister(const terraria_control_scope_t *scope,
                                                   const char *id) {
#if defined(__ANDROID__)
    return terraria_button_manager_unregister(scope, id);
#else
    return terraria_keybind_manager_unregister(scope, id);
#endif
}
#endif
