/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_BUTTON_MANAGER_H
#define TEFKERNEL_CORE_BUTTON_MANAGER_H

#include "../../tef_api.h"
#include "control.h"
#include <stdbool.h>
#include <stddef.h>

/* Identity strings are copied. All calls must run on the game thread.
 * Each identity component follows the button id grammar (1..64 characters).
 * Existing consumers must rebuild against this descriptor and scoped API. */
typedef terraria_control_scope_t terraria_button_scope_t;

/* Decoded, tightly packed RGBA8, top row first, straight alpha.
 * Pixels are copied during registration; the caller retains its buffer. */
typedef struct terraria_button_image_t {
    const unsigned char *rgba;
    size_t size;
    int width;
    int height;
} terraria_button_image_t;
#if defined(__ANDROID__)
#ifdef __cplusplus
extern "C" {
#endif

typedef terraria_control_callback_t terraria_button_callback_t;
typedef struct terraria_button_desc_t {
    terraria_button_scope_t scope;
    const char *id;
    const char *name;
    const terraria_button_image_t *icon;
    bool show_label;
} terraria_button_desc_t;

/* 带回调的按钮配置。 */
typedef struct {
    terraria_button_desc_t button;
    terraria_button_callback_t on_press, on_release;
    void *user;
} terraria_button_control_desc_t;

DEFINE_FUNCTION(bool, terraria_button_manager_register,
                const terraria_button_desc_t *desc)
DEFINE_FUNCTION(bool, terraria_button_manager_register_png,
                const terraria_button_control_desc_t *desc, const char *path)
DEFINE_FUNCTION(bool, terraria_button_manager_register_control,
                const terraria_button_control_desc_t *desc)
DEFINE_FUNCTION(bool, terraria_button_manager_unregister, const terraria_button_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(void, terraria_button_manager_unregister_owner,
                const terraria_button_scope_t *scope)

#ifdef __cplusplus
}
#endif
#endif
#endif
