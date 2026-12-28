/*******************************************************************************
 * File: button_manager
 * Project: tefkernel
 * Created: 2026/11/03
 * Author: eternalfuture-e38299
 * Github: https://github.com/eternalfuture-e38299
 *
 * MIT License
 *
 * Copyright (c) 2026 eternalfuture-e38299
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *******************************************************************************/

#ifndef TEFKERNEL_BUTTON_MANAGER_H
#define TEFKERNEL_BUTTON_MANAGER_H

#include <stdbool.h>
#include <stddef.h>

#include "../core/button_manager.h"

#if defined(__ANDROID__)
#ifdef __cplusplus
extern "C" {
#endif

DEFINE_FUNCTION(bool, terraria_button_manager_available, void)
DEFINE_FUNCTION(const char *, terraria_button_manager_error, void)
/* 已废弃：绑定存档位置由内核统一管理（工作目录），传入的目录会被忽略。
 * 保留该入口只为让既有加载器的接口探测不失败。 */
DEFINE_FUNCTION(void, terraria_button_manager_configure_storage,
                const char *directory)
DEFINE_FUNCTION(void, terraria_button_manager_install, void)
DEFINE_FUNCTION(void, terraria_button_manager_shutdown, void)

DEFINE_FUNCTION(bool, terraria_button_manager_down, const terraria_button_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_button_manager_pressed, const terraria_button_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_button_manager_released, const terraria_button_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_button_manager_set_enabled, const terraria_button_scope_t *scope,
                const char *id, bool value)
DEFINE_FUNCTION(bool, terraria_button_manager_set_visible, const terraria_button_scope_t *scope,
                const char *id, bool value)

#ifdef __cplusplus
}
#endif
#endif

#endif
