/*******************************************************************************
 * File: keybind_manager
 * Project: tefkernel
 * Created: 2026/11/10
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

#ifndef TEFKERNEL_KEYBIND_MANAGER_H
#define TEFKERNEL_KEYBIND_MANAGER_H

#include <stdbool.h>
#include <stddef.h>

#include "../core/keybind_manager.h"

#if !defined(__ANDROID__)
#ifdef __cplusplus
extern "C" {
#endif

DEFINE_FUNCTION(bool, terraria_keybind_manager_available, void)
DEFINE_FUNCTION(const char *, terraria_keybind_manager_error, void)
DEFINE_FUNCTION(void, terraria_keybind_manager_install, void)
DEFINE_FUNCTION(void, terraria_keybind_manager_shutdown, void)

DEFINE_FUNCTION(bool, terraria_keybind_manager_down, const terraria_keybind_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_keybind_manager_pressed, const terraria_keybind_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_keybind_manager_released, const terraria_keybind_scope_t *scope,
                const char *id)
DEFINE_FUNCTION(bool, terraria_keybind_manager_set_enabled,
                const terraria_keybind_scope_t *scope, const char *id, bool value)

#ifdef __cplusplus
}
#endif
#endif /* !__ANDROID__ */

#endif /* TEFKERNEL_KEYBIND_MANAGER_H */
