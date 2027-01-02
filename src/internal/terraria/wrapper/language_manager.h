/*******************************************************************************
 * tefkernel - language_manager
 * Copyright (C) 2026 eternalfuture-e38299
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 *
 * Author: eternalfuture-e38299
 * GitHub: https://github.com/eternalfuture-e38299
 * Created: 2026/9/16
 *******************************************************************************/

#ifndef TEFKERNEL_INTERNAL_LANGUAGE_MANAGER_H
#define TEFKERNEL_INTERNAL_LANGUAGE_MANAGER_H

#include "terraria/wrapper/language_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

void terraria_language_manager_init();
/* 解析 TEFModUI 标签，缺少当前语言时回退到英语。 */
const char *terraria_language_manager_ui_text(const char *key);

// Windows 专用：确保 LanguageManager 在 LocalizedText.Empty 之前完成静态初始化
void terraria_language_manager_ensure_initialized();

#ifdef __cplusplus
}
#endif

#endif // TEFKERNEL_INTERNAL_LANGUAGE_MANAGER_H
