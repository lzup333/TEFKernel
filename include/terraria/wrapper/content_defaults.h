/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CONTENT_DEFAULTS_H
#define TEFKERNEL_CONTENT_DEFAULTS_H

#include "../../patchlib/type.h"
#include "../core/content_api.h"
#include "audio_manager.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

DEFINE_FUNCTION(void, terraria_content_write_default, patch_handle_t instance,
                patch_handle_t field, patch_type_t type, const void *value)

/** 返回旅途、经典、专家、大师、传奇对应的下标。 */
DEFINE_FUNCTION(int, terraria_content_difficulty_tier, float difficulty)

/* 为物品、弹幕或 NPC 设置实例默认字段。值会复制，支持数值和布尔类型。
 * 字段名使用游戏字段名；每次 SetDefaults 时在 Mod 回调之前写入。 */
DEFINE_FUNCTION(bool, terraria_content_set_default, terraria_content_kind_t kind,
                void *content, const char *field_name, patch_type_t type, const void *value)

/* 绑定托管对象字段；内核保活对象，注销内容时释放。 */
DEFINE_FUNCTION(bool, terraria_content_set_object_default, terraria_content_kind_t kind,
                void *content, const char *field_name, patch_handle_t value)

/* 读取已登记的默认值；value_size 至少为该类型的大小。 */
DEFINE_FUNCTION(bool, terraria_content_get_default, terraria_content_kind_t kind,
                void *content, const char *field_name, patch_type_t type,
                void *value, size_t value_size)

/* 将其他内容的名称写入整数字段；实例创建时解析，支持尚未分配 ID 的内容。
 * 找不到引用时写入 fallback。 */
DEFINE_FUNCTION(bool, terraria_content_set_reference, terraria_content_kind_t kind,
                void *content, const char *field_name, terraria_content_kind_t target_kind,
                const char *reference, int fallback)

/* NPC 难度属性按世界难度覆盖；传奇未设置时使用大师属性。 */
DEFINE_FUNCTION(bool, terraria_content_set_npc_difficulty_default,
                void *npc, int tier, const char *field_name, patch_type_t type,
                const void *value)

void terraria_content_apply_defaults(terraria_content_kind_t kind, void *content,
                                    patch_handle_t instance);
void terraria_content_forget_defaults(terraria_content_kind_t kind, void *content);

/* 把原版 SoundID 的样式写入实例字段，例如 Item.UseSound。 */
DEFINE_FUNCTION(bool, terraria_content_set_vanilla_sound, patch_handle_t instance,
                const char *entity_class, const char *field, const char *sound_id)
/* 为内容绑定原版音效，实例初始化时自动写入。 */
DEFINE_FUNCTION(bool, terraria_content_bind_vanilla_sound, terraria_content_kind_t kind,
                void *content, const char *field, const char *sound_id)

typedef enum {
    TERRARIA_SOUND_USE,
    TERRARIA_SOUND_HIT,
    TERRARIA_SOUND_DEATH,
    TERRARIA_SOUND_INTERACT
} terraria_content_sound_event_t;

/* 音源由调用方持有；注销内容或解除绑定后才能释放音源。 */
DEFINE_FUNCTION(bool, terraria_content_bind_sound, terraria_content_kind_t kind,
                void *content, terraria_content_sound_event_t event, terraria_audio_t *audio)

/* 按实体坐标播放已绑定的音源；图格直接使用世界坐标。 */
void terraria_content_play_sound(terraria_content_kind_t kind, void *content,
                                terraria_content_sound_event_t event, float x, float y);
void terraria_content_play_entity_sound(terraria_content_kind_t kind, void *content,
                                       terraria_content_sound_event_t event,
                                       const char *entity_class, patch_handle_t instance);
void terraria_content_forget_sound(terraria_content_kind_t kind, void *content);

#ifdef __cplusplus
}
#endif

#endif
