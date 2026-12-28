/*******************************************************************************
 * tefkernel - string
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
 * Created: 2026/1/11
 *******************************************************************************/

#include "patchlib/struct/string.h"
#include "../../il2cpp_api.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "internal/log.h"

char* patchlib_string_cstr(patch_handle_t str) {
    TEKLOG_DEBUG("patchlib_string_cstr called: str=%p", str);
    
    if (!patchlib_is_valid(str)) {
        TEKLOG_ERROR("Invalid string handle");
        return NULL;
    }
    
    char *text = il2cpp_string_cstr(str);
#if defined(_WIN32)
    if (!text) return NULL;
    // 托管端通过 AllocHGlobal 分配，调用方则约定使用 free。
    const size_t size = strlen(text) + 1;
    char *copy = malloc(size);
    if (copy) memcpy(copy, text, size);
    LocalFree((HLOCAL)text);
    return copy;
#else
    return text;
#endif
}
