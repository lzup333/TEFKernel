/*******************************************************************************
 * tefkernel - asset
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
 * Created: 2026/7/26
 *******************************************************************************/

#include "terraria/asset.h"
#include "internal/terraria/asset.h"

#include "internal/log.h"
#include "patchlib/field.h"
#include "patchlib/il2cpp_api.h"
#include "patchlib/method.h"
#include "patchlib/struct/string.h"
#include "terraria/texture2d.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "../../../libs/stb/stb_image.h"

#if defined(__ANDROID__)
#include "terraria/core/button_manager.h"

bool terraria_button_manager_register_png(const terraria_button_control_desc_t *desc,
                                         const char *path) {
    if (!desc || !path) return false;
    int width, height;
    unsigned char *pixels = stbi_load(path, &width, &height, NULL, 4);
    if (!pixels) return false;

    terraria_button_image_t icon = {pixels, (size_t)width * height * 4, width, height};
    terraria_button_control_desc_t button = *desc;
    button.button.icon = &icon;
    bool registered = terraria_button_manager_register_control(&button);
    stbi_image_free(pixels);
    return registered;
}
#endif

static patch_handle_t load_png_frames(const char *path, int frame, int frames, int repeat) {
    if (!path || frames < 1 || frame < -1 || frame >= frames || repeat < 1) return PATCH_NULL;
    int width = 0, height = 0, channels = 0;
    unsigned char *pixels = stbi_load(path, &width, &height, &channels, 4);
    if (!pixels) return PATCH_NULL;
    if (height % frames || height / frames > INT_MAX / repeat) {
        stbi_image_free(pixels);
        return PATCH_NULL;
    }
    int frame_height = height / frames;
    int output_height = frame_height * repeat;
    if (width <= 0 || output_height <= 0 || (size_t)width > SIZE_MAX / 4 / (size_t)output_height) {
        stbi_image_free(pixels);
        return PATCH_NULL;
    }
    const size_t stride = (size_t)width * 4;
    const size_t size = stride * (size_t)output_height;
    unsigned char *data = malloc(size);
    if (!data) { stbi_image_free(pixels); return PATCH_NULL; }
    for (int y = 0; y < output_height; ++y) {
        int source_frame = frame < 0 ? (y / frame_height) % frames : frame;
        int source_y = source_frame * frame_height + y % frame_height;
#if defined(__ANDROID__)
        int destination_y = output_height - 1 - y;
#else
        int destination_y = y;
#endif
        memcpy(data + (size_t)destination_y * stride, pixels + (size_t)source_y * stride, stride);
    }
    stbi_image_free(pixels);
    /* 游戏纹理使用预乘透明度。 */
    for (size_t i = 0; i < size; i += 4)
        for (int c = 0; c < 3; ++c)
            data[i + c] = (unsigned char)((data[i + c] * data[i + 3] + 127) / 255);
    patch_handle_t texture = terraria_texture2d_create(width, output_height, TEXTURE_FORMAT_RGBA32, data, size);
    free(data);
    return texture;
}

patch_handle_t terraria_texture2d_load_png(const char *path) {
    return load_png_frames(path, 0, 1, 1);
}

patch_handle_t terraria_asset_load_png_frames(const char *path, int frame, int frames, int repeat) {
    patch_handle_t texture = load_png_frames(path, frame, frames, repeat);
    if (!patchlib_is_valid(texture)) return PATCH_NULL;
    patch_handle_t type = terraria_texture2d_get_class();
    patch_handle_t asset = terraria_asset_create(type, texture);
    patchlib_free(type);
    patchlib_free(texture);
    return asset;
}

patch_handle_t terraria_asset_load_png(const char *path) {
    patch_handle_t texture = terraria_texture2d_load_png(path);
    if (!patchlib_is_valid(texture)) return PATCH_NULL;
    patch_handle_t type = terraria_texture2d_get_class();
    patch_handle_t asset = terraria_asset_create(type, texture);
    patchlib_free(type);
    patchlib_free(texture);
    return asset;
}

static patch_handle_t asset_class = PATCH_NULL;

void terraria_asset_init() {
    asset_class = patchlib_type_get_type("ReLogic.Content", "Asset`1");
}

patch_handle_t terraria_asset_get_generic_class(patch_handle_t element_type) {
    if (!patchlib_is_valid(asset_class)) {
        TEKLOG_ERROR("Asset`1 class not initialized");
        return PATCH_NULL;
    }

    if (!patchlib_is_valid(element_type)) {
        TEKLOG_ERROR("Invalid element type");
        return PATCH_NULL;
    }

    // 准备泛型参数
    tefstd_vector_t generic_types;
    tefstd_vector_init(&generic_types, sizeof(patch_handle_t));

#if defined(__ANDROID__)
    // Android 上需要获取 mono 类型。这里沿用 Asset<object>：
    // 物品图标等既有路径已证明可用；真正的问题是挂起期间对象被 GC，
    // 不是泛型参数。改动泛型参数反而会引入额外风险。
    patch_handle_t obj_type = patchlib_type_get_mono_type(patchlib_get_basic_type(PATCH_OBJECT));
    if (!patchlib_is_valid(obj_type)) {
        TEKLOG_ERROR("Failed to get mono type for element type");
        tefstd_vector_destroy(&generic_types);
        return PATCH_NULL;
    }
    tefstd_vector_push_back(&generic_types, &obj_type);
#else
    tefstd_vector_push_back(&generic_types, &element_type);
#endif

    // 创建泛型类型 Asset`1[element_type]
    patch_handle_t generic_class = patchlib_type_make_generic_type(asset_class, &generic_types);

    tefstd_vector_destroy(&generic_types);

    if (!patchlib_is_valid(generic_class)) {
        TEKLOG_ERROR("Failed to create generic class Asset`1[%p]", element_type);
        return PATCH_NULL;
    }

    TEKLOG_DEBUG("Created generic class Asset`1[%p]: %p", element_type, generic_class);
    return generic_class;
}


patch_handle_t terraria_asset_create(patch_handle_t type, patch_handle_t value) {
    patch_handle_t asset_generic_class = terraria_asset_get_generic_class(type);

    patch_handle_t asset_ctor = patchlib_type_get_method_by_param_count(asset_generic_class, ".ctor", 1);
    patch_handle_t asset_value = patchlib_type_get_field(asset_generic_class, "<Value>k__BackingField");
    if (!asset_value) {
        asset_value = patchlib_type_get_field(asset_generic_class, "Value");
    }

    patch_handle_t null_str = patchlib_string_create("");
    patch_handle_t asset = PATCH_NULL;
    // void set_State(AssetState value)
    patch_handle_t set_state = patchlib_type_get_method_by_param_count(asset_generic_class, "set_State", 1);

#if !defined(__ANDROID__)
    void *args[1] = { &null_str };
    patchlib_constructor_invoke(asset_ctor, &asset, args);
#else
    asset = patchlib_type_new_instance(asset_generic_class);
#endif

    if (patchlib_is_valid(value) && patchlib_is_valid(asset_value))
        patchlib_field_set_value(asset_value, asset, &value);

    /* Android 上没有走构造函数，Name / State 都需要手动补；
     * 否则 Main.LoadWings 看到 State==0 会拿空 Name 去 Request。 */
    patch_handle_t asset_state_field = patchlib_type_get_field(
            asset_generic_class, "<State>k__BackingField");
    if (!patchlib_is_valid(asset_state_field))
        asset_state_field = patchlib_type_get_field(asset_generic_class, "State");
    int asset_state = 2;
    if (patchlib_is_valid(asset_state_field))
        patchlib_field_set_value(asset_state_field, asset, &asset_state);
    else if (patchlib_is_valid(set_state)) {
        void *iargs[1] = { &asset_state };
        patchlib_method_invoke_args(set_state, asset, NULL, iargs);
    }

    patch_handle_t asset_name_field = patchlib_type_get_field(
            asset_generic_class, "<Name>k__BackingField");
    if (!patchlib_is_valid(asset_name_field))
        asset_name_field = patchlib_type_get_field(asset_generic_class, "Name");
    if (patchlib_is_valid(asset_name_field) && patchlib_is_valid(null_str))
        patchlib_field_set_value(asset_name_field, asset, &null_str);

    patchlib_free(asset_generic_class);
    patchlib_free(asset_ctor);
    patchlib_free(asset_value);
    patchlib_free(set_state);
    patchlib_free(asset_state_field);
    patchlib_free(asset_name_field);
    patchlib_free(null_str);

    return asset;
}

patch_handle_t terraria_asset_get_value(patch_handle_t asset) {
    if (!patchlib_is_valid(asset)) return PATCH_NULL;

    patch_handle_t asset_generic_class = il2cpp_object_get_class(asset);
    if (!patchlib_is_valid(asset_generic_class)) return PATCH_NULL;

    patch_handle_t asset_value =
            patchlib_type_get_field(asset_generic_class,
                                    "<Value>k__BackingField");
    if (!patchlib_is_valid(asset_value))
        asset_value = patchlib_type_get_field(asset_generic_class, "Value");

    patch_handle_t result = PATCH_NULL;
    if (patchlib_is_valid(asset_value))
        patchlib_field_get_value(asset_value, asset, &result);

    patchlib_free(asset_generic_class);
    patchlib_free(asset_value);

    return result;
}
