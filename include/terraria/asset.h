/*******************************************************************************
 * File: asset
 * Project: tefkernel
 * Created: 2026/7/26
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

#ifndef TEFKERNEL_ASSET_H
#define TEFKERNEL_ASSET_H

#include "../tef_api.h"
#include "../patchlib/type.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 创建资源
 * @param type 资源类型
 * @param value 资源值
 * @return 资源实例
 */
DEFINE_FUNCTION(patch_handle_t, terraria_asset_create, patch_handle_t type, patch_handle_t value)

/**
 * @brief 获取指定类型的 Asset`1 泛型类句柄
 * @param element_type 元素类型句柄（如 Texture2D, LocalizedText 等）
 * @return 泛型 Asset`1[element_type] 的类句柄，失败返回 PATCH_NULL
 */
DEFINE_FUNCTION(patch_handle_t, terraria_asset_get_generic_class, patch_handle_t element_type)

/**
 * @brief 获取资源值
 * @param asset 资源句柄
 * @return 资源句柄
 */
DEFINE_FUNCTION(patch_handle_t, terraria_asset_get_value, patch_handle_t asset)

/* 从 PNG 文件创建纹理资源；返回的句柄由调用方按 PatchLib 规则释放。 */
DEFINE_FUNCTION(patch_handle_t, terraria_asset_load_png, const char *path)
/* 从纵向排列的 PNG 中取一帧；repeat 为输出帧数，帧索引从 0 开始。 */
DEFINE_FUNCTION(patch_handle_t, terraria_asset_load_png_frames, const char *path,
                int frame, int frames, int repeat)
/* 加载 PNG 为 Texture2D；用于 Buff 等直接持有纹理的内容。 */
DEFINE_FUNCTION(patch_handle_t, terraria_texture2d_load_png, const char *path)

#ifdef __cplusplus
}
#endif
#endif //TEFKERNEL_ASSET_H
