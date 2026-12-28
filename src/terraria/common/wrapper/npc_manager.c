/*******************************************************************************
 * tefkernel - npc_manager
 * Copyright (C) 2026 eternalfuture-e38299
 *
 * 自定义 NPC：注册 / ID 分配 / 贴图 / SetDefaults / AI 分发 / 生成。
 * 结构与 projectile_manager 同构。
 *******************************************************************************/

#include "internal/terraria/wrapper/npc_manager.h"
#include "internal/log.h"
#include "internal/terraria/wrapper/item_manager.h"
#include "internal/terraria/entity.h"
#include "internal/terraria/core/save/tef_world_save.h"

#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/property.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/dictionary.h"
#include "patchlib/struct/list.h"
#include "patchlib/struct/string.h"
#include "patchlib/il2cpp_api.h"
#include "terraria/asset.h"
#include "terraria/wrapper/language_manager.h"
#include "terraria/texture2d.h"
#include "terraria/wrapper/content_defaults.h"
#include "terraria/core/content_api.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__ANDROID__)
#include "internal/terraria/core/tile_pe_patch.h"
#endif


static patch_handle_t npc_class = PATCH_NULL;
static patch_handle_t f_type = PATCH_NULL;
static patch_handle_t f_net_id = PATCH_NULL;
static patch_handle_t f_active = PATCH_NULL;
static patch_handle_t f_life = PATCH_NULL;
static patch_handle_t f_life_max = PATCH_NULL;
static patch_handle_t f_damage = PATCH_NULL;
static patch_handle_t f_defense = PATCH_NULL;
static patch_handle_t f_def_life_max = PATCH_NULL;
static patch_handle_t f_def_damage = PATCH_NULL;
static patch_handle_t f_def_defense = PATCH_NULL;
static patch_handle_t f_set_frame_size = PATCH_NULL;
static patch_handle_t f_ai_style = PATCH_NULL;
static patch_handle_t f_no_smoothing_by_type = PATCH_NULL;

/* 城镇 NPC 的朝向/走帧（原版 NPC.FindFrame 的 switch 不含自定义 type，
 * 见 find_frame_postfix 的注释）。 */
static patch_handle_t f_direction = PATCH_NULL;        /* Entity.direction */
static patch_handle_t f_sprite_direction = PATCH_NULL;  /* NPC.spriteDirection */
static patch_handle_t f_npc_velocity = PATCH_NULL;      /* Entity.velocity */
static patch_handle_t f_frame = PATCH_NULL;             /* NPC.frame (Rectangle) */
static patch_handle_t f_frame_counter = PATCH_NULL;    /* NPC.frameCounter (double) */
static patch_handle_t f_extra_frames_count = PATCH_NULL; /* NPCID.Sets.ExtraFramesCount */
static patch_handle_t f_npc_ai = PATCH_NULL;            /* NPC.ai (float[]) */
static patch_handle_t m_can_talk = PATCH_NULL;           /* NPC.get_CanTalk */
static patch_handle_t f_attack_frame_count = PATCH_NULL; /* NPCID.Sets.AttackFrameCount */
static patch_handle_t f_attack_time = PATCH_NULL;        /* NPCID.Sets.AttackTime */
static patch_hook_id_t h_find_frame = PATCH_HOOK_INVALID_ID;
static bool g_frame_fields_resolved = false;
static bool g_find_frame_tried = false;

typedef struct {
    terraria_npc_handle_t *npc;
    terraria_npc_pre_ai_fn pre;
    terraria_npc_post_ai_fn post;
    void (*frame)(terraria_npc_handle_t *, patch_handle_t, int);
    void (*spawn)(terraria_npc_handle_t *, patch_handle_t, patch_handle_t);
    terraria_npc_pre_ai_fn pre_draw;
    terraria_npc_post_ai_fn post_draw;
} npc_ai_callbacks;

static tefstd_vector_t g_ai_callbacks;
static patch_hook_id_t h_npc_draw = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_on_spawn = PATCH_HOOK_INVALID_ID;
static terraria_npc_handle_t *custom_from_instance(patch_handle_t instance);
/* 桌面端前后置钩子按调用深度保存状态，避免重入时串到其他 NPC。 */
static _Thread_local unsigned g_ai_depth;
static _Thread_local bool g_ai_skipped[256];

static npc_ai_callbacks *find_ai_callbacks(terraria_npc_handle_t *npc) {
    for (size_t i = 0; i < tefstd_vector_size(&g_ai_callbacks); ++i) {
        npc_ai_callbacks *callbacks = tefstd_vector_at(&g_ai_callbacks, i);
        if (callbacks->npc == npc)
            return callbacks;
    }
    return NULL;
}

bool terraria_npc_manager_set_ai_callbacks(terraria_npc_handle_t *npc,
                                           terraria_npc_pre_ai_fn pre_ai,
                                           terraria_npc_post_ai_fn post_ai) {
    if (!npc)
        return false;
    npc_ai_callbacks *existing = find_ai_callbacks(npc);
    if (existing) {
        existing->pre = pre_ai;
        existing->post = post_ai;
        return true;
    }
    npc_ai_callbacks callbacks = {.npc = npc, .pre = pre_ai, .post = post_ai};
    return tefstd_vector_push_back(&g_ai_callbacks, &callbacks);
}

bool terraria_npc_manager_set_frame_callback(
        terraria_npc_handle_t *npc,
        void (*callback)(terraria_npc_handle_t *, patch_handle_t, int)) {
    if (!npc)
        return false;
    npc_ai_callbacks *callbacks = find_ai_callbacks(npc);
    if (!callbacks) {
        npc_ai_callbacks entry = {.npc = npc, .frame = callback};
        return tefstd_vector_push_back(&g_ai_callbacks, &entry);
    }
    callbacks->frame = callback;
    return true;
}

static void on_spawn_postfix(patch_handle_t instance, void **args, void *result,
                             const patch_method_signature_t *signature) {
    (void)result;
    (void)signature;
    terraria_npc_handle_t *npc = custom_from_instance(instance);
    npc_ai_callbacks *callbacks = npc ? find_ai_callbacks(npc) : NULL;
    if (!callbacks || !callbacks->spawn)
        return;
    patch_handle_t source = args && args[0] ? *(patch_handle_t *)args[0] : PATCH_NULL;
    callbacks->spawn(npc, instance, source);
}

bool terraria_npc_manager_set_spawn_callback(
        terraria_npc_handle_t *npc,
        void (*callback)(terraria_npc_handle_t *, patch_handle_t, patch_handle_t)) {
    if (!npc)
        return false;
    if (callback && h_on_spawn == PATCH_HOOK_INVALID_ID) {
        patch_handle_t method = patchlib_type_get_method_by_param_count(npc_class, "OnSpawn", 1);
        if (patchlib_is_valid(method)) {
            h_on_spawn = patchlib_install_prepost_hook(method, NULL, on_spawn_postfix);
            patchlib_free(method);
        }
        if (h_on_spawn == PATCH_HOOK_INVALID_ID)
            return false;
    }
    npc_ai_callbacks *callbacks = find_ai_callbacks(npc);
    if (!callbacks) {
        npc_ai_callbacks entry = {.npc = npc, .spawn = callback};
        return tefstd_vector_push_back(&g_ai_callbacks, &entry);
    }
    callbacks->spawn = callback;
    return true;
}


/* DrawNPCDirect 的第二个参数是 NPC，另一个 PE 重载由世界绘制调用。 */
static npc_ai_callbacks *get_draw_callbacks(void **args, patch_handle_t *instance) {
    *instance = args && args[1] ? *(patch_handle_t *)args[1] : PATCH_NULL;
    terraria_npc_handle_t *npc = custom_from_instance(*instance);
    return npc ? find_ai_callbacks(npc) : NULL;
}

static bool npc_draw_prefix(patch_handle_t self, void **args,
                            const patch_method_signature_t *sig, void *result) {
    (void)self; (void)sig; (void)result;
    patch_handle_t npc;
    npc_ai_callbacks *callbacks = get_draw_callbacks(args, &npc);
    return callbacks && callbacks->pre_draw && !callbacks->pre_draw(callbacks->npc, npc);
}

static void npc_draw_postfix(patch_handle_t self, void **args, void *result,
                             const patch_method_signature_t *sig) {
    (void)self; (void)result; (void)sig;
    patch_handle_t npc;
    npc_ai_callbacks *callbacks = get_draw_callbacks(args, &npc);
    if (callbacks && callbacks->post_draw)
        callbacks->post_draw(callbacks->npc, npc);
}

bool terraria_npc_manager_set_draw_callbacks(terraria_npc_handle_t *npc,
                                             terraria_npc_pre_ai_fn pre,
                                             terraria_npc_post_ai_fn post) {
    if (!npc)
        return false;
    if (h_npc_draw == PATCH_HOOK_INVALID_ID) {
        patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
        if (!patchlib_is_valid(main))
            return false;
#if defined(__ANDROID__)
        const int parameter_count = 6;
#else
        const int parameter_count = 4;
#endif
        patch_handle_t draw = patchlib_type_get_method_by_param_count(main, "DrawNPCDirect", parameter_count);
        if (patchlib_is_valid(draw)) {
            h_npc_draw = patchlib_install_prepost_hook(draw, npc_draw_prefix, npc_draw_postfix);
            patchlib_free(draw);
        }
        patchlib_free(main);
        if (h_npc_draw == PATCH_HOOK_INVALID_ID)
            return false;
    }
    npc_ai_callbacks *callbacks = find_ai_callbacks(npc);
    if (!callbacks) {
        npc_ai_callbacks entry = {.npc = npc, .pre_draw = pre, .post_draw = post};
        return tefstd_vector_push_back(&g_ai_callbacks, &entry);
    }
    callbacks->pre_draw = pre;
    callbacks->post_draw = post;
    return true;
}

static void forget_ai_callbacks(terraria_npc_handle_t *npc) {
    npc_difficulty_forget(npc);
    for (size_t i = 0; i < tefstd_vector_size(&g_ai_callbacks); ++i) {
        npc_ai_callbacks *callbacks = tefstd_vector_at(&g_ai_callbacks, i);
        if (callbacks->npc == npc) {
            tefstd_vector_erase(&g_ai_callbacks, i, NULL);
            return;
        }
    }
}

/* NPC.type 字段偏移（dump.cs 确认实际偏移为 0x164），初始化时尝试通过 IL2CPP API 动态获取 */
static int g_npc_type_offset = 0x164;

static inline int get_npc_type(void *instance) {
    if (!instance) return -1;
#if defined(__ANDROID__)
    /* Android 的 patch_handle_t 就是对象指针，可以直接按偏移读 */
    if (g_npc_type_offset >= 0) {
        return *(const int *)((const char *)instance + g_npc_type_offset);
    }
#endif
    /* 桌面端 patch_handle_t 是 GCHandle，必须先解引用成对象再读字段；
     * 直接算偏移会读到 GCHandle 结构里，fault addr 落在很小的地址上。 */
    int type = -1;
    if (patchlib_is_valid(f_type)) {
        patchlib_field_get_value(f_type, instance, &type);
    }
    return type;
}

static patch_handle_t npc_id_count = PATCH_NULL;       /* NPCID.Count (short) */
static patch_handle_t f_texture_npc = PATCH_NULL;      /* TextureAssets.Npc */
static patch_handle_t f_npc_frame_count = PATCH_NULL;  /* Main.npcFrameCount */
static patch_hook_id_t h_set_defaults = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_town_room_reset = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_player_update = PATCH_HOOK_INVALID_ID;
static patch_handle_t f_player_no_aggro = PATCH_NULL;
static patch_hook_id_t h_npc_loot = PATCH_HOOK_INVALID_ID;
static patch_handle_t f_sync_net_mode = PATCH_NULL;
static patch_handle_t f_has_room = PATCH_NULL;  /* TownRoomManager._hasRoom */
static patch_hook_id_t h_ai = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_spawn_an_npc = PATCH_HOOK_INVALID_ID;
static patch_handle_t f_spawn_day_time = PATCH_NULL;
static patch_handle_t f_spawn_surface = PATCH_NULL;
static patch_handle_t f_spawn_underground = PATCH_NULL;
static patch_handle_t f_spawn_cavern = PATCH_NULL;
static patch_handle_t f_spawn_ocean = PATCH_NULL;
static patch_handle_t f_main_players = PATCH_NULL;
static patch_handle_t f_main_rand = PATCH_NULL;
#if defined(__ANDROID__)
static patch_hook_id_t h_lang_get_npc_name = PATCH_HOOK_INVALID_ID;
#endif
static bool g_npc_static_inited = false;

void terraria_npc_manager_init_static_once(void) {
    if (g_npc_static_inited)
        return;
    g_npc_static_inited = true;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **pp = tefstd_vector_at(&g_terraria_npc_registry, i);
        if (pp && *pp && (*pp)->npc_ops.init_static)
            (*pp)->npc_ops.init_static(*pp);
    }
}

/* 原版 NPCID.Count（697）。桌面端之后会把 NPCID.Count 抬高用于绘制，
 * 所以内核内部一律用这个缓存值做 base，避免 nid 计算被改掉。 */
static int g_npc_base = 697;

/* NPC.boss / NPCID.Sets.BossHeadTextures：boss=true 的自定义 NPC 在
 * 小地图/大地图上会画一个 Boss 头像（BossHeadTextures 默认 -1 = 不画）。 */
static patch_handle_t f_npc_boss = PATCH_NULL;
static patch_handle_t f_boss_head_textures = PATCH_NULL;
static patch_handle_t f_npc_head_boss = PATCH_NULL;

#if defined(__ANDROID__)
/* Android: NPCID.Count 是 const 697，Main.DrawNPCs 的 type < NPCID.Count
 * 会把自定义 NPC 跳过。这里在 DrawNPCs 后置里手动补画。 */
static patch_handle_t m_draw_direct = PATCH_NULL;
static patch_handle_t f_main_sprite_batch = PATCH_NULL;
static patch_handle_t f_main_screen_pos = PATCH_NULL;
static patch_handle_t m_screen_pos_get = PATCH_NULL;
static patch_handle_t f_main_npc_arr = PATCH_NULL;
static patch_handle_t f_npc_hide = PATCH_NULL;
static patch_handle_t f_npc_behind_tiles = PATCH_NULL;
static patch_hook_id_t h_draw_npcs = PATCH_HOOK_INVALID_ID;

static void draw_npcs_postfix(patch_handle_t this, void **args, void *result,
                              const patch_method_signature_t *sig_info) {
    (void) result;
    (void) sig_info;
    if (!this || !args || !args[0] || !patchlib_is_valid(m_draw_direct))
        return;

    if (!patchlib_is_valid(f_main_sprite_batch) ||
        !patchlib_is_valid(m_screen_pos_get) ||
        !patchlib_is_valid(f_main_npc_arr) ||
        !patchlib_is_valid(f_npc_hide) ||
        !patchlib_is_valid(f_npc_behind_tiles) ||
        !patchlib_is_valid(f_active) ||
        !patchlib_is_valid(f_type))
        return;

    const bool behind = *(bool *) args[0];
    patch_handle_t sb = PATCH_NULL;
    /* Main.spriteBatch / screenPosition 是静态字段，instance 必须传 NULL */
    patchlib_field_get_value(f_main_sprite_batch, NULL, &sb);
    if (!patchlib_is_valid(sb)) return;

    float screen_pos[2] = {0.0f, 0.0f};
    patchlib_method_invoke_args(m_screen_pos_get, NULL, screen_pos, NULL);

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(f_main_npc_arr, NULL, &arr);
    if (!patchlib_is_valid(arr)) return;

    const size_t n = patchlib_array_length(arr);
    const size_t custom = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < n; ++i) {
        patch_handle_t npc = PATCH_NULL;
        if (!patchlib_array_at(arr, i, &npc) || !npc) continue;
        bool active = false, hide = false, npc_behind = false;
        int type = 0;
        patchlib_field_get_value(f_active, npc, &active);
        patchlib_field_get_value(f_npc_hide, npc, &hide);
        patchlib_field_get_value(f_npc_behind_tiles, npc, &npc_behind);
        patchlib_field_get_value(f_type, npc, &type);
        const int nid = type - g_npc_base;
        if (active && !hide && type > 0 && nid >= 0 && nid < (int) custom &&
            npc_behind == behind) {
            void *dargs[4] = {&sb, &npc, (void *) &behind, screen_pos};
            patchlib_method_invoke_args(m_draw_direct, this, NULL, dargs);
        }
        patchlib_free(npc);
    }
    patchlib_free(arr);
}
#endif

/* ------------------------------------------------------------------ */
/* 注册表                                                              */
/* ------------------------------------------------------------------ */











int terraria_npc_id_get_count(void) {
    if (g_npc_base > 0)
        return g_npc_base;
    short count = 0;
    if (patchlib_is_valid(npc_id_count)) {
        patchlib_field_get_value(npc_id_count, NULL, &count);
        if (count > 0)
            g_npc_base = count;
    }
    return count;
}







/* ------------------------------------------------------------------ */
/* 数组扩容                                                            */
/* ------------------------------------------------------------------ */

/* 用原数组里出现次数最多的元素填充新槽位（NPCID.Sets 里很多集合
 * 的默认值不是 0，例如 TrailCacheLength = 10）。 */
static void fill_new_slots_with_modal(patch_handle_t old_array,
                                      patch_handle_t new_array,
                                      const size_t old_len,
                                      const size_t new_len) {
    enum { MAX_UNIQ = 64, EBUF = 64 };
    if (!patchlib_is_valid(old_array) || !patchlib_is_valid(new_array) ||
        old_len == 0 || new_len <= old_len)
        return;

    uint64_t keys[MAX_UNIQ];
    int counts[MAX_UNIQ];
    uint8_t vals[MAX_UNIQ][EBUF];
    int nu = 0;
    uint8_t buf[EBUF];

    for (size_t i = 0; i < old_len; ++i) {
        memset(buf, 0, EBUF);
        if (!patchlib_array_at(old_array, i, buf))
            continue;
        uint64_t key = 0;
        memcpy(&key, buf, sizeof(key));
        int found = -1;
        for (int j = 0; j < nu; ++j) {
            if (keys[j] == key) {
                found = j;
                break;
            }
        }
        if (found >= 0) {
            counts[found]++;
        } else if (nu < MAX_UNIQ) {
            keys[nu] = key;
            memcpy(vals[nu], buf, EBUF);
            counts[nu] = 1;
            nu++;
        }
    }
    if (nu == 0)
        return;

    int best = 0;
    for (int j = 1; j < nu; ++j)
        if (counts[j] > counts[best])
            best = j;
    for (size_t i = old_len; i < new_len; ++i)
        if (!patchlib_array_set(new_array, i, vals[best]))
            break;
}

static bool field_is_array(patch_handle_t field) {
    patch_handle_t t = patchlib_field_get_type_handle(field);
    if (!patchlib_is_valid(t))
        return false;
    const char *name = patchlib_type_get_name(t);
    bool is_array = false;
    if (name) {
        const size_t len = strlen(name);
        is_array = len >= 2 && strcmp(name + len - 2, "[]") == 0;
    }
    patchlib_free(t);
    return is_array;
}

/* 把按 NPC type 索引的静态数组扩到 new_size；只处理长度正好等于 base 的数组 */
static void resize_static_array(patch_handle_t field, const char *name,
                                const int base, const int new_size,
                                const bool modal, const int int_fill,
                                const bool fill_with_int) {
    if (!patchlib_is_valid(field)) {
        TEKLOG_DEBUG("npc resize: field %s not found", name ? name : "?");
        return;
    }
    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(field, NULL, &array);
    if (!patchlib_is_valid(array))
        return;

    const size_t len = patchlib_array_length(array);
    if (len + 8 < (size_t) base || len >= (size_t) new_size) {
        TEKLOG_DEBUG("npc resize: %s len=%zu != base=%d, skip",
                     name ? name : "?", len, base);
        patchlib_free(array);
        return;
    }

    patch_handle_t bigger = PATCH_NULL;
    if (fill_with_int) {
        int fill = int_fill;
        bigger = patchlib_array_resize(array, (size_t) new_size, &fill);
    } else {
        bigger = patchlib_array_resize(array, (size_t) new_size, NULL);
    }
    if (patchlib_is_valid(bigger)) {
        if (modal)
            fill_new_slots_with_modal(array, bigger, len, (size_t) new_size);
        patchlib_field_set_value(field, NULL, &bigger);
        TEKLOG_DEBUG("npc resize: %s %zu -> %d", name ? name : "?", len, new_size);
        patchlib_free(bigger);
    } else {
        TEKLOG_ERROR("npc resize: %s resize failed", name ? name : "?");
    }
    patchlib_free(array);
}

/* 处理 Sets 里的所有数组成员 */
static int resize_sets_arrays(const char *ns, const char *cls, const char *inner,
                              const int base, const int new_size,
                              const bool exclude_town_groups) {
    patch_handle_t cls_h = patchlib_type_get_type(ns, cls);
    if (!patchlib_is_valid(cls_h))
        return 0;
    patch_handle_t sets = patchlib_type_get_inner_type(cls_h, inner);
    patchlib_free(cls_h);
    if (!patchlib_is_valid(sets))
        return 0;

    tefstd_vector_t fields;
    tefstd_vector_init(&fields, sizeof(patch_handle_t));
    patchlib_type_get_fields(sets, false, &fields);
    int resized = 0;
    for (size_t i = 0; i < fields.size; ++i) {
        patch_handle_t field = *(patch_handle_t *) tefstd_vector_at(&fields, i);
        if (!patchlib_is_valid(field))
            continue;
        const char *name = patchlib_field_get_name(field);
        if (!patchlib_field_is_static(field) || patchlib_field_is_const(field) ||
            !field_is_array(field) || !name) {
            patchlib_free(field);
            continue;
        }
        if (strcmp(name, "Factory") == 0 || strcmp(name, "Count") == 0 ||
            (exclude_town_groups && strcmp(name, "TownNPCsFramingGroups") == 0)) {
            patchlib_free(field);
            continue;
        }

        patch_handle_t array = PATCH_NULL;
        patchlib_field_get_value(field, NULL, &array);
        if (!array) {
            patchlib_free(field);
            continue;
        }
        const size_t len = patchlib_array_length(array);
        if (len + 8 >= (size_t) base && len < (size_t) new_size) {
            patch_handle_t bigger =
                    patchlib_array_resize(array, (size_t) new_size, NULL);
            if (patchlib_is_valid(bigger)) {
                fill_new_slots_with_modal(array, bigger, len, (size_t) new_size);
                patchlib_field_set_value(field, NULL, &bigger);
                resized++;
                patchlib_free(bigger);
            } else {
                TEKLOG_ERROR("npc resize: %s.%s.%s failed",
                             cls, inner, name);
            }
        }
        patchlib_free(array);
        patchlib_free(field);
    }
    tefstd_vector_destroy(&fields);
    patchlib_free(sets);
    return resized;
}

/* 粗暴但有效：把某个类上所有「长度 == base 的静态数组」全部扩到 new_size。
 * 和 item_manager 的 resize_all_class_sets 一个思路，宁可多扩，不要漏扩。 */
static int resize_all_static_arrays(const char *ns, const char *cls,
                                    const int base, const int new_size,
                                    const char *const *excludes,
                                    const size_t n_excludes,
                                    const bool modal) {
    patch_handle_t cls_h = patchlib_type_get_type(ns, cls);
    if (!patchlib_is_valid(cls_h)) return 0;

    tefstd_vector_t fields;
    tefstd_vector_init(&fields, sizeof(patch_handle_t));
    patchlib_type_get_fields(cls_h, false, &fields);
    int done = 0;
    for (size_t i = 0; i < fields.size; ++i) {
        patch_handle_t f = *(patch_handle_t *) tefstd_vector_at(&fields, i);
        if (!patchlib_is_valid(f)) continue;
        const char *name = patchlib_field_get_name(f);
        bool skip = !patchlib_field_is_static(f) ||
                    patchlib_field_is_const(f) || !field_is_array(f) || !name;
        if (!skip) {
            for (size_t j = 0; j < n_excludes; ++j)
                if (excludes && excludes[j] && strcmp(name, excludes[j]) == 0)
                    skip = true;
        }
        if (skip) {
            patchlib_free(f);
            continue;
        }
        patch_handle_t arr = PATCH_NULL;
        patchlib_field_get_value(f, NULL, &arr);
        if (!arr) {
            patchlib_free(f);
            continue;
        }
        if (patchlib_array_length(arr) == (size_t) base) {
            patch_handle_t bigger =
                    patchlib_array_resize(arr, (size_t) new_size, NULL);
            if (patchlib_is_valid(bigger)) {
                if (modal) {
                    const size_t old_len = patchlib_array_length(arr);
                    fill_new_slots_with_modal(arr, bigger, old_len,
                                              (size_t) new_size);
                }
                patchlib_field_set_value(f, NULL, &bigger);
                done++;
                patchlib_free(bigger);
            } else {
                TEKLOG_ERROR("npc resize: %s.%s.%s failed", cls, name, "resize");
            }
        }
        patchlib_free(arr);
        patchlib_free(f);
    }
    tefstd_vector_destroy(&fields);
    patchlib_free(cls_h);
    return done;
}

/* Check the actual player instance before vanilla NPC collision.
 * Desktop constructor hooks currently skip ConstructorInfo callbacks, and
 * receiving SyncNPC does not pass through the server's spawn-time sweep. */
static bool player_update_prefix(patch_handle_t this, void **args,
                                const patch_method_signature_t *sig_info,
                                void *result) {
    (void) args;
    (void) result;
    (void) sig_info;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (!this || !count || !patchlib_is_valid(f_player_no_aggro)) return false;
    const size_t need = (size_t) g_npc_base + count;
    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(f_player_no_aggro, this, &array);
    if (!patchlib_is_valid(array)) return false;
    const size_t old_len = patchlib_array_length(array);
    if (old_len < need) {
        patch_handle_t bigger = patchlib_array_resize(array, need, NULL);
        if (patchlib_is_valid(bigger)) {
            patchlib_field_set_value(f_player_no_aggro, this, &bigger);
            patchlib_free(bigger);
        }
    }
    patchlib_free(array);
    return false;
}

/* 扩容某个类型上的实例数组（如 Player.npcTypeNoAggro） */
static void resize_player_arrays(const int base, const int new_size) {
    (void) base;
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t player_cls = patchlib_type_get_type("Terraria", "Player");
    if (!patchlib_is_valid(main_cls) || !patchlib_is_valid(player_cls))
        return;
    patch_handle_t f_players = patchlib_type_get_field(main_cls, "player");
    patch_handle_t f_no_aggro =
            patchlib_type_get_field(player_cls, "npcTypeNoAggro");

    if (patchlib_is_valid(f_players) && patchlib_is_valid(f_no_aggro)) {
        patch_handle_t players = PATCH_NULL;
        patchlib_field_get_value(f_players, NULL, &players);
        if (patchlib_is_valid(players)) {
            const size_t n = patchlib_array_length(players);
            int patched = 0;
            for (size_t i = 0; i < n; ++i) {
                patch_handle_t player = PATCH_NULL;
                if (!patchlib_array_at(players, i, &player) || !player)
                    continue;
                patch_handle_t arr = PATCH_NULL;
                patchlib_field_get_value(f_no_aggro, player, &arr);
                if (arr && patchlib_array_length(arr) < (size_t) new_size) {
                    patch_handle_t bigger =
                            patchlib_array_resize(arr, (size_t) new_size, NULL);
                    if (patchlib_is_valid(bigger)) {
                        patchlib_field_set_value(f_no_aggro, player, &bigger);
                        patched++;
                        patchlib_free(bigger);
                    }
                }
                if (arr) patchlib_free(arr);
                patchlib_free(player);
            }
            if (patched > 0)
                TEKLOG_DEBUG("npc resize: npcTypeNoAggro %d/%zu players", patched, n);
        }
        if (patchlib_is_valid(players)) patchlib_free(players);
    }
    if (patchlib_is_valid(f_players)) patchlib_free(f_players);
    if (patchlib_is_valid(f_no_aggro)) patchlib_free(f_no_aggro);
    patchlib_free(main_cls);
    patchlib_free(player_cls);
}

/* Lang._npcNameCache (LocalizedText[]) 按 NPCID.Count 定长。
 * 新槽位填一个自建的 LocalizedText：不要用原数组元素当 fill ——
 * array_at 拿到的是借用句柄，跨到 array_resize 里会踩坏 GC。 */
static void resize_npc_name_cache(const int base, const int new_size) {
    patch_handle_t lang_cls = patchlib_type_get_type("Terraria", "Lang");
    if (!patchlib_is_valid(lang_cls))
        return;
    patch_handle_t f = patchlib_type_get_field(lang_cls, "_npcNameCache");
    patchlib_free(lang_cls);
    if (!patchlib_is_valid(f))
        return;

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(f, NULL, &arr);
    if (!patchlib_is_valid(arr) || patchlib_array_length(arr) != (size_t) base) {
        if (patchlib_is_valid(arr)) patchlib_free(arr);
        patchlib_free(f);
        return;
    }

    TEKLOG_DEBUG("npc resize: Lang._npcNameCache %d -> %d...", base, new_size);
    patch_handle_t text = terraria_language_manager_create_localized_text(
            "NPCName.ModNPC", "Mod NPC");
    /* 不能给 array_resize 传引用型 fill：桌面端这条路会崩。
     * 先 NULL 扩容，再逐个 array_set（和贴图数组同一套写法）。 */
    patch_handle_t bigger =
            patchlib_array_resize(arr, (size_t) new_size, NULL);
    if (patchlib_is_valid(bigger)) {
        patchlib_field_set_value(f, NULL, &bigger);
        if (patchlib_is_valid(text)) {
            for (int i = base; i < new_size; ++i)
                patchlib_array_set(bigger, (size_t) i, &text);
        }
        TEKLOG_DEBUG("npc resize: Lang._npcNameCache done");
        patchlib_free(bigger);
    }
    if (patchlib_is_valid(text)) patchlib_free(text);
    patchlib_free(arr);
    patchlib_free(f);
}

/* SceneMetrics.ClosestNPCPosition 是每个实例一份、按 NPC type 索引的
 * Vector2[]；SceneMetrics.ScanNPCPositions 会直接 ClosestNPCPosition[npc.type]。
 * Main 上持有 _playerSceneMetrics / _cameraSceneMetrics 两个实例。 */
static void resize_scene_metrics(const int base, const int new_size) {
    patch_handle_t sm_cls = patchlib_type_get_type("Terraria", "SceneMetrics");
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    if (!patchlib_is_valid(sm_cls) || !patchlib_is_valid(main_cls)) {
        if (patchlib_is_valid(sm_cls)) patchlib_free(sm_cls);
        if (patchlib_is_valid(main_cls)) patchlib_free(main_cls);
        return;
    }
    patch_handle_t f_pos = patchlib_type_get_field(sm_cls, "ClosestNPCPosition");
    static const char *inst_fields[] = {"_playerSceneMetrics",
                                        "_cameraSceneMetrics"};
    int done = 0;
    for (size_t i = 0; i < sizeof(inst_fields) / sizeof(inst_fields[0]); ++i) {
        patch_handle_t f_inst = patchlib_type_get_field(main_cls, inst_fields[i]);
        if (!patchlib_is_valid(f_inst)) continue;
        patch_handle_t inst = PATCH_NULL;
        patchlib_field_get_value(f_inst, NULL, &inst);
        patchlib_free(f_inst);
        if (!patchlib_is_valid(inst)) continue;
        patch_handle_t arr = PATCH_NULL;
        patchlib_field_get_value(f_pos, inst, &arr);
        if (patchlib_is_valid(arr) &&
            patchlib_array_length(arr) == (size_t) base) {
            patch_handle_t bigger =
                    patchlib_array_resize(arr, (size_t) new_size, NULL);
            if (patchlib_is_valid(bigger)) {
                patchlib_field_set_value(f_pos, inst, &bigger);
                done++;
                patchlib_free(bigger);
            }
        }
        if (patchlib_is_valid(arr)) patchlib_free(arr);
        patchlib_free(inst);
    }
    if (patchlib_is_valid(f_pos)) patchlib_free(f_pos);
    patchlib_free(sm_cls);
    patchlib_free(main_cls);
    TEKLOG_DEBUG("npc resize: SceneMetrics.ClosestNPCPosition %d instance(s)", done);
}

/* 住房标记按 NPC type 索引。扩容时保留已有住房分配。 */
static bool resize_town_room_array(patch_handle_t manager, int total) {
    if (!patchlib_is_valid(manager) || !patchlib_is_valid(f_has_room))
        return false;

    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(f_has_room, manager, &array);
    if (!patchlib_is_valid(array))
        return false;
    const size_t length = patchlib_array_length(array);
    if (length >= (size_t)total) {
        patchlib_free(array);
        return true;
    }

    patch_handle_t bigger = patchlib_array_resize(array, (size_t)total, NULL);
    patchlib_free(array);
    if (!patchlib_is_valid(bigger)) {
        TEKLOG_ERROR("npc resize: TownRoomManager._hasRoom %zu -> %d failed", length, total);
        return false;
    }

    patchlib_field_set_value(f_has_room, manager, &bigger);
    patchlib_free(bigger);
    patch_handle_t current = PATCH_NULL;
    patchlib_field_get_value(f_has_room, manager, &current);
    const bool resized = patchlib_is_valid(current) && patchlib_array_length(current) >= (size_t)total;
    patchlib_free(current);
    if (resized)
        TEKLOG_DEBUG("npc resize: TownRoomManager._hasRoom %zu -> %d", length, total);
    else
        TEKLOG_ERROR("npc resize: TownRoomManager._hasRoom writeback failed");
    return resized;
}

bool terraria_npc_manager_ensure_town_rooms(int total) {
    patch_handle_t world = patchlib_type_get_type("Terraria", "WorldGen");
    if (!patchlib_is_valid(world))
        return false;
    patch_handle_t field = patchlib_type_get_field(world, "TownManager");
    patch_handle_t manager = PATCH_NULL;
    if (patchlib_is_valid(field))
        patchlib_field_get_value(field, PATCH_NULL, &manager);
    const bool ok = resize_town_room_array(manager, total);
    patchlib_free(manager);
    patchlib_free(field);
    patchlib_free(world);
    return ok;
}

/* NPCID.Sets.Factory._size 是 SetFactory 创建新集合时使用的长度。
 * 它不会随 Sets 里的静态数组一起被扩到 NPCID.Count + custom，
 * 所以 Mod 之后用 Factory.Create*Set 自建集合仍只有基础长度。
 */
static void resize_npc_set_factory(const int new_size) {
    patch_handle_t npcid = patchlib_type_get_type("Terraria.ID", "NPCID");
    if (!patchlib_is_valid(npcid)) return;
    patch_handle_t sets = patchlib_type_get_inner_type(npcid, "Sets");
    patchlib_free(npcid);
    if (!patchlib_is_valid(sets)) return;

    patch_handle_t f_factory = patchlib_type_get_field(sets, "Factory");
    patchlib_free(sets);
    if (!patchlib_is_valid(f_factory)) return;

    patch_handle_t factory = PATCH_NULL;
    patchlib_field_get_value(f_factory, NULL, &factory);
    patchlib_free(f_factory);
    if (!patchlib_is_valid(factory)) return;

    patch_handle_t sf = patchlib_type_get_type("Terraria.ID", "SetFactory");
    if (!patchlib_is_valid(sf)) return;
    patch_handle_t f_size = patchlib_type_get_field(sf, "_size");
    patchlib_free(sf);
    if (!patchlib_is_valid(f_size)) return;

    int size = new_size;
    patchlib_field_set_value(f_size, factory, &size);
    patchlib_free(f_size);
    patchlib_free(factory);
    TEKLOG_DEBUG("npc resize: NPCID.Sets.Factory._size -> %d", new_size);
}

/* （已移除 _WIN64 的 NPCID.Count 按方法重写方案：兼容副本由
 * PatchTerraria 摘除 Count 字段的 readonly，CoreCLR 不再折叠，
 * 运行时抬高全局生效，与 Linux/Mono 一致。配套的 tefloader
 * FieldReadHook / il2cpp_api 声明一并移除。） */

static void install_npc_loot_hook(void);
static void apply_named_npc_loot(terraria_npc_handle_t *npc, patch_handle_t instance);
static void forget_named_npc_loot(terraria_npc_handle_t *npc);

void terraria_npc_manager_resize(void) {
    const size_t custom = tefstd_vector_size(&g_terraria_npc_registry);
    if (custom == 0)
        return;
    const int base = g_npc_base;
    if (base <= 0)
        return;
    const int new_size = base + (int) custom;

    /* 1) TextureAssets.Npc[] */
    resize_static_array(f_texture_npc, "TextureAssets.Npc", base, new_size,
                        false, 0, false);

    /* 2) Main.npcFrameCount[]（新槽位必须 >= 1，否则绘制时除以 0） */
    resize_static_array(f_npc_frame_count, "Main.npcFrameCount", base, new_size,
                        false, 1, true);

    /* 3) NPCID.Sets.* */
    int resized = resize_sets_arrays("Terraria.ID", "NPCID", "Sets", base,
                                     new_size, true);
    TEKLOG_DEBUG("npc resize: NPCID.Sets %d array(s) resized (base=%d -> %d)",
                resized, base, new_size);

    /* 4) 粗暴 sweep：Main / NPC 上所有长度 == base 的静态数组
     *    （townNPCCanSpawn / slimeRainNPC / npcCatchable /
     *      ShimmeredTownNPCs / npcsFoundForCheckActive ... 都在里面） */
    static const char *main_excludes[] = {"npcFrameCount"};
    int main_done = resize_all_static_arrays("Terraria", "Main", base, new_size,
                                             main_excludes, 1, false);
    int npc_done = resize_all_static_arrays("Terraria", "NPC", base, new_size,
                                            NULL, 0, false);
    /* 其它按 NPC type 索引的静态表（众数填充，保留 Factory 默认值） */
    int emote_done = resize_all_static_arrays("Terraria.GameContent.UI",
                                              "EmoteBubble", base, new_size,
                                              NULL, 0, true);
    int dialogue_done = resize_all_static_arrays("Terraria.GameContent",
                                                 "ConditionalDialogue", base,
                                                 new_size, NULL, 0, true);
    int critter_done = resize_all_static_arrays(
            "Terraria.GameContent.Tile_Entities", "TECritterAnchor", base,
            new_size, NULL, 0, true);
    int dmg_done = resize_all_static_arrays("Terraria.GameContent",
                                            "NPCDamageTracker", base, new_size,
                                            NULL, 0, true);
    TEKLOG_DEBUG("npc resize: Main %d, NPC %d, EmoteBubble %d, ConditionalDialogue %d, TECritterAnchor %d, NPCDamageTracker %d",
                main_done, npc_done, emote_done, dialogue_done, critter_done,
                dmg_done);

    /* 5) Player.npcTypeNoAggro（每个玩家一份） */
    resize_player_arrays(base, new_size);

    /* 6) Lang._npcNameCache */
    resize_npc_name_cache(base, new_size);

    /* 7) SceneMetrics.ClosestNPCPosition */
    resize_scene_metrics(base, new_size);

    /* 8) WorldGen.TownManager._hasRoom（.ctor 钩子覆盖不到的既有实例） */
    terraria_npc_manager_ensure_town_rooms(new_size);

    /* 9) NPCID.Sets.Factory._size（Mod 后续自建按 type 索引的集合用） */
    resize_npc_set_factory(new_size);

#if !defined(__ANDROID__)
    /* Main.DrawNPCs 的循环条件是 type < NPCID.Count。桌面端 Count 是
     * static readonly：Linux/Mono 无 JIT 折叠可直接抬高；Windows x64
     * 兼容副本的 readonly 已由 PatchTerraria 摘除（CoreCLR 不再折叠
     * 普通 static），同样直接抬高。手机端是 const，改不了。 */
    short total = (short) new_size;
    patchlib_field_set_value(npc_id_count, NULL, &total);
    short actual = 0;
    patchlib_field_get_value(npc_id_count, NULL, &actual);
    if (actual != total)
        TEKLOG_ERROR("npc resize: NPCID.Count expected=%d actual=%d", new_size,
                     (int) actual);
#endif
    npc_town_resize_candidates(base, new_size);
    /* 配置了 town.attack 的居民写入攻击 Sets（AI 入口与攻击帧）。 */
    npc_town_sync_attack_sets(new_size);
    npc_extra_resize(base, new_size);
#if !defined(__ANDROID__)
    /* 安装钩子会触发 Mono JIT，必须等 Count 更新后才编译 NPCLoot。 */
    if (actual == total)
        install_npc_loot_hook();
#endif
}

/* ------------------------------------------------------------------ */
/* 贴图                                                                */
/* ------------------------------------------------------------------ */

static patch_handle_t make_placeholder_texture(void) {
    static unsigned char px[16 * 16 * 4];
    for (int i = 0; i < 16 * 16; ++i) {
        px[i * 4 + 0] = 255;
        px[i * 4 + 1] = 0;
        px[i * 4 + 2] = 255;
        px[i * 4 + 3] = 255;
    }
    patch_handle_t tex = terraria_texture2d_create(16, 16, TEXTURE_FORMAT_RGBA32,
                                                   px, sizeof(px));
    if (!patchlib_is_valid(tex))
        return PATCH_NULL;
    patch_handle_t cls = terraria_texture2d_get_class();
    patch_handle_t asset = terraria_asset_create(cls, tex);
    if (patchlib_is_valid(cls)) patchlib_free(cls);
    if (patchlib_is_valid(tex)) patchlib_free(tex);
    return asset;
}

void terraria_npc_manager_init_texture2d(void) {
    const size_t custom = tefstd_vector_size(&g_terraria_npc_registry);
    if (custom == 0 || !patchlib_is_valid(f_texture_npc))
        return;

    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(f_texture_npc, NULL, &array);
    if (!patchlib_is_valid(array))
        return;

    const size_t len = patchlib_array_length(array);
    patch_handle_t placeholder = PATCH_NULL;
    int done = 0;
    for (size_t i = 0; i < custom; ++i) {
        terraria_npc_handle_t **pp =
                tefstd_vector_at(&g_terraria_npc_registry, i);
        if (!pp || !*pp)
            continue;
        terraria_npc_handle_t *h = *pp;
        if (h->runtime_id < 0 || (size_t) h->runtime_id >= len)
            continue;

        patch_handle_t tex = PATCH_NULL;
        if (h->npc_ops.get_texture)
            tex = h->npc_ops.get_texture(h);
        if (!patchlib_is_valid(tex)) {
            if (!patchlib_is_valid(placeholder)) {
                placeholder = make_placeholder_texture();
                if (!patchlib_is_valid(placeholder))
                    break;
            }
            tex = placeholder;
        }
        const bool tex_ok = patchlib_array_set(array, (size_t) h->runtime_id, &tex);

        /* 读 Asset<T>.Value，确认不是 null Asset */
        patch_handle_t asset_value = PATCH_NULL;
        if (patchlib_is_valid(tex)) {
            patch_handle_t t2d = terraria_texture2d_get_class();
            if (patchlib_is_valid(t2d)) {
                patch_handle_t asset_cls = terraria_asset_get_generic_class(t2d);
                if (patchlib_is_valid(asset_cls)) {
                    asset_value = patchlib_type_get_field(asset_cls,
                                                          "<Value>k__BackingField");
                    patchlib_free(asset_cls);
                }
                patchlib_free(t2d);
            }
        }
        patch_handle_t value = PATCH_NULL;
        if (patchlib_is_valid(asset_value))
            patchlib_field_get_value(asset_value, tex, &value);
        if (patchlib_is_valid(asset_value)) patchlib_free(asset_value);

        TEKLOG_DEBUG("npc texture[%d]: asset=%p value=%p set=%d", h->runtime_id,
                     (void *) tex, (void *) value, (int) tex_ok);

        if (patchlib_is_valid(f_npc_frame_count)) {
            patch_handle_t frames = PATCH_NULL;
            patchlib_field_get_value(f_npc_frame_count, NULL, &frames);
            if (patchlib_is_valid(frames)) {
                int n = h->frames > 0 ? h->frames : 1;
                patchlib_array_set(frames, (size_t) h->runtime_id, &n);
                patchlib_free(frames);
            }
        }
        done++;
    }
    patchlib_free(array);
    TEKLOG_DEBUG("npc textures: %d set", done);
}

/* ------------------------------------------------------------------ */
/* 钩子                                                                */
/* ------------------------------------------------------------------ */

static terraria_npc_handle_t *custom_from_instance(patch_handle_t inst) {
    if (!inst)
        return NULL;
    const int type = get_npc_type(inst);
    const int base = terraria_npc_id_get_count();
    const int nid = type - base;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (nid < 0 || nid >= (int) count)
        return NULL;
    terraria_npc_handle_t **pp =
            tefstd_vector_at(&g_terraria_npc_registry, (size_t) nid);
    return (pp && *pp) ? *pp : NULL;
}

/* 把自定义 Boss 头像 Asset 追加到 TextureAssets.NpcHeadBoss，
 * 返回新索引；失败返回 -1。 */
static int append_boss_head_asset(patch_handle_t asset) {
    if (!patchlib_is_valid(f_npc_head_boss) || !patchlib_is_valid(asset))
        return -1;

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(f_npc_head_boss, NULL, &arr);
    if (!patchlib_is_valid(arr)) return -1;

    const size_t len = patchlib_array_length(arr);
    patch_handle_t bigger = patchlib_array_resize(arr, len + 1, NULL);
    if (!patchlib_is_valid(bigger)) {
        patchlib_free(arr);
        return -1;
    }
    patchlib_array_set(bigger, len, &asset);
    patchlib_field_set_value(f_npc_head_boss, NULL, &bigger);
    patchlib_free(bigger);
    patchlib_free(arr);
    return (int) len;
}

/* NPC.SetDefaults(int Type, NPCSpawnParams) 后置 */
static void ensure_find_frame_hook(void);   /* 惰性安装 FindFrame 钩子 */

static void set_defaults_postfix(patch_handle_t this, void **args, void *result,
                                 const patch_method_signature_t *sig_info) {
    (void) result;
    (void) sig_info;
    ensure_find_frame_hook();   /* 惰性安装，见函数注释 */
    if (!this || !args || !args[0] || !patchlib_is_valid(f_type))
        return;

    int type = *(int *) args[0];
    const int nid = type - g_npc_base;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (nid < 0 || nid >= (int) count)
        return;

    terraria_npc_handle_t **pp =
            tefstd_vector_at(&g_terraria_npc_registry, (size_t) nid);
    if (!pp || !*pp)
        return;
    terraria_npc_handle_t *h = *pp;
    patchlib_field_set_value(f_type, this, &type);
    /* Both NewNPC and received SyncNPC run SetDefaults. Cover players loaded
     * after content initialization before vanilla AI starts targeting them. */
    resize_player_arrays(g_npc_base, g_npc_base + (int) count);
    terraria_content_apply_defaults(TERRARIA_CONTENT_NPC, h, this);
    if (h->npc_ops.set_defaults)
        h->npc_ops.set_defaults(h, this);
    npc_town_apply_defaults(h, this);
    npc_extra_apply_defaults(h, this);

    npc_difficulty_apply(h, this, args[1]);

    /* Vanilla UpdateNPC indexes NoMultiplayerSmoothingByAI[aiStyle]. tML
     * bounds-checks that access; use the preceding per-type short circuit
     * for custom AI (-1), without changing AI or network processing. */
    int ai_style = 0;
    if (patchlib_is_valid(f_ai_style))
        patchlib_field_get_value(f_ai_style, this, &ai_style);
    if (ai_style < 0 && patchlib_is_valid(f_no_smoothing_by_type)) {
        patch_handle_t flags = PATCH_NULL;
        patchlib_field_get_value(f_no_smoothing_by_type, NULL, &flags);
        if (patchlib_is_valid(flags)) {
            bool disabled = true;
            if ((size_t) type < patchlib_array_length(flags))
                patchlib_array_set(flags, (size_t) type, &disabled);
            patchlib_free(flags);
        }
    }

    /* Keep the network identity consistent with the registered type. */
    if (patchlib_is_valid(f_net_id)) {
        int net_id = type;
        patchlib_field_set_value(f_net_id, this, &net_id);
    }
    /* Snapshot callback changes, matching vanilla's tail after tML invokes
     * ModNPC.SetDefaults. */
    int life_max = 1, damage = 0, defense = 0;
    if (patchlib_is_valid(f_life_max))
        patchlib_field_get_value(f_life_max, this, &life_max);
    if (life_max <= 0) life_max = 1;
    if (patchlib_is_valid(f_damage))
        patchlib_field_get_value(f_damage, this, &damage);
    if (patchlib_is_valid(f_defense))
        patchlib_field_get_value(f_defense, this, &defense);
    if (patchlib_is_valid(f_life))
        patchlib_field_set_value(f_life, this, &life_max);
    if (patchlib_is_valid(f_def_life_max))
        patchlib_field_set_value(f_def_life_max, this, &life_max);
    if (patchlib_is_valid(f_def_damage))
        patchlib_field_set_value(f_def_damage, this, &damage);
    if (patchlib_is_valid(f_def_defense))
        patchlib_field_set_value(f_def_defense, this, &defense);
    /* Rebuild the frame after mod defaults using the registered texture. */
    if (patchlib_is_valid(f_set_frame_size)) {
        bool rebuild = true;
        patchlib_field_set_value(f_set_frame_size, this, &rebuild);
    }

    /* boss=true 的自定义 NPC：给一个 Boss 头像索引，小地图才画得出来 */
    if (patchlib_is_valid(f_npc_boss) && patchlib_is_valid(f_boss_head_textures)) {
        bool is_boss = false;
        patchlib_field_get_value(f_npc_boss, this, &is_boss);
        if (is_boss) {
            patch_handle_t arr = PATCH_NULL;
            patchlib_field_get_value(f_boss_head_textures, NULL, &arr);
            if (patchlib_is_valid(arr) &&
                patchlib_array_length(arr) > (size_t) type) {
                int cur = -1;
                patchlib_array_at(arr, (size_t) type, &cur);
                if (cur < 0) {
                    int head = 0;   /* 0 = 克苏鲁之眼头像（默认） */
                    if (h->npc_ops.get_boss_head) {
                        patch_handle_t asset = h->npc_ops.get_boss_head(h);
                        if (patchlib_is_valid(asset)) {
                            int custom = append_boss_head_asset(asset);
                            if (custom >= 0) head = custom;
                            patchlib_free(asset);
                        }
                    }
                    patchlib_array_set(arr, (size_t) type, &head);
                    TEKLOG_DEBUG("npc boss head[%d] = %d%s", type, head,
                                head > 0 ? " (custom)" : "");
                }
            }
            if (patchlib_is_valid(arr)) patchlib_free(arr);
        }
    }
}

/* PC 的构造函数回调不会运行，因此在 clearWorld 重建住房管理器后补扩。 */
static void town_room_reset_postfix(patch_handle_t instance, void **args, void *result,
                                    const patch_method_signature_t *sig_info) {
    (void)args;
    (void)result;
    (void)sig_info;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (!count)
        return;
    const int total = g_npc_base + (int)count;
#if defined(__ANDROID__)
    resize_town_room_array(instance, total);
#else
    (void)instance;
    terraria_npc_manager_ensure_town_rooms(total);
#endif
}

#if defined(__ANDROID__)
/* 手机端 Lang.GetNPCName 仅判断 netID < 697，超出就返回 Empty，导致自定义 NPC 名字不显示。 */
static bool lang_get_npc_name_prefix(patch_handle_t this, void **args,
                                     const patch_method_signature_t *sig_info,
                                     void *result) {
    (void)this;
    (void)sig_info;
    if (!args || !args[0] || !result) {
        return false;
    }
    const int net_id = *(const int *)args[0];
    if (net_id < g_npc_base) {
        return false;
    }

    terraria_npc_handle_t *h = terraria_npc_manager_get_npc(net_id);
    if (!h) {
        return false;
    }

    static patch_handle_t lang_cls = PATCH_NULL;
    static patch_handle_t f_cache = PATCH_NULL;
    if (!patchlib_is_valid(f_cache)) {
        lang_cls = patchlib_type_get_type("Terraria", "Lang");
        if (patchlib_is_valid(lang_cls)) {
            f_cache = patchlib_type_get_field(lang_cls, "_npcNameCache");
        }
    }

    patch_handle_t cache = PATCH_NULL;
    patch_handle_t text = PATCH_NULL;
    if (patchlib_is_valid(f_cache)) {
        patchlib_field_get_value(f_cache, PATCH_NULL, &cache);
    }
    if (patchlib_is_valid(cache) &&
        (size_t)net_id < patchlib_array_length(cache)) {
        patchlib_array_at(cache, (size_t)net_id, &text);
    }
    if (patchlib_is_valid(cache)) {
        patchlib_free(cache);
    }
    if (!patchlib_is_valid(text)) {
        char *key = terraria_entity_make_key(TEF_ENTITY(h), "npc_name");
        if (key) {
            text = terraria_language_manager_get_localized_text(key);
            free(key);
        }
    }
    if (!patchlib_is_valid(text)) {
        return false;
    }

    *(patch_handle_t *)result = text;
    return true;
}
#endif

void terraria_npc_manager_init_localized_text(void) {
    const size_t custom = tefstd_vector_size(&g_terraria_npc_registry);
    if (custom == 0) {
        return;
    }

    patch_handle_t lang_cls = patchlib_type_get_type("Terraria", "Lang");
    if (!patchlib_is_valid(lang_cls)) {
        return;
    }
    patch_handle_t f_cache = patchlib_type_get_field(lang_cls, "_npcNameCache");
    patch_handle_t cache = PATCH_NULL;
    if (patchlib_is_valid(f_cache)) {
        patchlib_field_get_value(f_cache, PATCH_NULL, &cache);
    }
    if (patchlib_is_valid(cache)) {
        const size_t cache_len = patchlib_array_length(cache);
        int applied = 0;
        for (size_t i = 0; i < custom; ++i) {
            terraria_npc_handle_t **pp =
                    tefstd_vector_at(&g_terraria_npc_registry, i);
            if (!pp || !*pp || (*pp)->runtime_id < 0 ||
                (size_t)(*pp)->runtime_id >= cache_len) {
                continue;
            }
            char *key = terraria_entity_make_key(TEF_ENTITY(*pp), "npc_name");
            if (!key) {
                continue;
            }
            patch_handle_t lt = terraria_language_manager_get_localized_text(key);
            if (patchlib_is_valid(lt)) {
                patchlib_array_set(cache, (size_t)(*pp)->runtime_id, &lt);
                patchlib_free(lt);
                applied++;
            }
            free(key);
        }
        TEKLOG_DEBUG("npc l10n: %d custom NPC name(s) written to Lang._npcNameCache",
                    applied);
        patchlib_free(cache);
    }
    if (patchlib_is_valid(f_cache)) {
        patchlib_free(f_cache);
    }
    patchlib_free(lang_cls);
}

/* NPC.NPCLoot() 后置：自定义 NPC 的击杀统计 / 旗帜 / 掉落回调 */
static void npc_loot_postfix(patch_handle_t this, void **args, void *result,
                             const patch_method_signature_t *sig_info) {
    (void) args;
    (void) result;
    (void) sig_info;
    terraria_npc_handle_t *h = custom_from_instance(this);
    if (!h) return;

    /* 原版只在单机和服务端处理掉落，客机不得重复生成物品。 */
    int net_mode = 0;
    if (patchlib_is_valid(f_sync_net_mode))
        patchlib_field_get_value(f_sync_net_mode, PATCH_NULL, &net_mode);
    if (net_mode == 1)
        return;

    int type = -1;
    if (patchlib_is_valid(f_type))
        patchlib_field_get_value(f_type, this, &type);
    TEKLOG_DEBUG("npc loot: type=%d on_death=%d", type,
                 h->npc_ops.on_death ? 1 : 0);
    if (h->npc_ops.on_death)
        h->npc_ops.on_death(h, this);
    apply_named_npc_loot(h, this);
}

static void install_npc_loot_hook(void) {
    if (h_npc_loot != PATCH_HOOK_INVALID_ID)
        return;

    patch_handle_t loot = patchlib_type_get_method_by_param_count(npc_class, "NPCLoot", 0);
    if (!patchlib_is_valid(loot))
        return;

    h_npc_loot = patchlib_install_prepost_hook(loot, NULL, npc_loot_postfix);
    patchlib_free(loot);
    if (h_npc_loot != PATCH_HOOK_INVALID_ID)
        TEKLOG_DEBUG("npc: hooked NPC.NPCLoot (%d)", (int)h_npc_loot);
}

/* ---- 自定义 AI 的自动联机同步 ----
 *
 * 只要 Mod 给自定义 NPC 注册了 ai 回调，内核就自动负责同步，Mod 不需要
 * 接触 netUpdate：
 *   - 服务端：在回调前后比较消息 23 会携带的状态（position/velocity/
 *     life/active），发生变化就按原版语义设置 netUpdate。
 *   - 客机：不设置同步标记，位置以原版同步包为准。
 *   - 单机：不做额外处理。
 * 真正的发包仍由原版 NPC.UpdateNetworkCode 负责，内核不构造数据包。 */
static patch_handle_t f_sync_position = PATCH_NULL;
static patch_handle_t f_sync_velocity = PATCH_NULL;
static patch_handle_t f_sync_life = PATCH_NULL;
static patch_handle_t f_sync_active = PATCH_NULL;
static patch_handle_t f_sync_ai = PATCH_NULL;
static patch_handle_t f_sync_net_update = PATCH_NULL;

static void ensure_sync_fields(void) {
    if (patchlib_is_valid(f_sync_net_update) &&
        patchlib_is_valid(f_sync_net_mode))
        return;
    if (patchlib_is_valid(npc_class)) {
        f_sync_position = patchlib_type_get_field(npc_class, "position");
        f_sync_velocity = patchlib_type_get_field(npc_class, "velocity");
        f_sync_life = patchlib_type_get_field(npc_class, "life");
        f_sync_active = patchlib_type_get_field(npc_class, "active");
        f_sync_ai = patchlib_type_get_field(npc_class, "ai");
        f_sync_net_update = patchlib_type_get_field(npc_class, "netUpdate");
    }
    if (!patchlib_is_valid(f_sync_net_mode)) {
        patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
        if (patchlib_is_valid(main_cls)) {
            f_sync_net_mode = patchlib_type_get_field(main_cls, "netMode");
            patchlib_free(main_cls);
        }
    }
}

/* Message 23 also carries ai[0..3]. Read the four floats without allocating
 * for every NPC every tick. */
static void read_ai_values(patch_handle_t inst, float values[4]) {
    memset(values, 0, sizeof(float) * 4);
    if (!patchlib_is_valid(f_sync_ai))
        return;
    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(f_sync_ai, inst, &array);
    if (!patchlib_is_valid(array))
        return;
    for (size_t i = 0; i < 4; ++i)
        patchlib_array_at(array, i, &values[i]);
    patchlib_free(array);
}

static int current_network_mode(void) {
    int mode = 0;
    if (patchlib_is_valid(f_sync_net_mode))
        patchlib_field_get_value(f_sync_net_mode, NULL, &mode);
    return mode;
}

static void invoke_custom_ai(terraria_npc_handle_t *h, patch_handle_t inst) {
    if (!h || !h->npc_ops.ai)
        return;
    ensure_sync_fields();

    if (current_network_mode() != 2) {
        h->npc_ops.ai(h, inst);
        return;
    }

    float before_position[2] = {0.0f, 0.0f};
    float before_velocity[2] = {0.0f, 0.0f};
    int before_life = 0;
    bool before_active = false;
    float before_ai[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (patchlib_is_valid(f_sync_position))
        patchlib_field_get_value(f_sync_position, inst, before_position);
    if (patchlib_is_valid(f_sync_velocity))
        patchlib_field_get_value(f_sync_velocity, inst, before_velocity);
    if (patchlib_is_valid(f_sync_life))
        patchlib_field_get_value(f_sync_life, inst, &before_life);
    if (patchlib_is_valid(f_sync_active))
        patchlib_field_get_value(f_sync_active, inst, &before_active);
    read_ai_values(inst, before_ai);

    h->npc_ops.ai(h, inst);

    float after_position[2] = {0.0f, 0.0f};
    float after_velocity[2] = {0.0f, 0.0f};
    int after_life = 0;
    bool after_active = false;
    float after_ai[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (patchlib_is_valid(f_sync_position))
        patchlib_field_get_value(f_sync_position, inst, after_position);
    if (patchlib_is_valid(f_sync_velocity))
        patchlib_field_get_value(f_sync_velocity, inst, after_velocity);
    if (patchlib_is_valid(f_sync_life))
        patchlib_field_get_value(f_sync_life, inst, &after_life);
    if (patchlib_is_valid(f_sync_active))
        patchlib_field_get_value(f_sync_active, inst, &after_active);
    read_ai_values(inst, after_ai);

    const bool changed =
            memcmp(before_position, after_position, sizeof before_position) != 0 ||
            memcmp(before_velocity, after_velocity, sizeof before_velocity) != 0 ||
            memcmp(before_ai, after_ai, sizeof before_ai) != 0 ||
            before_life != after_life ||
            before_active != after_active;
    if (changed && patchlib_is_valid(f_sync_net_update)) {
        bool update = true;
        patchlib_field_set_value(f_sync_net_update, inst, &update);
    }
}

static void town_npc_swing(terraria_npc_handle_t *h, patch_handle_t this);

#if defined(__ANDROID__)
typedef void (*npc_ai_fn)(void *this);
static npc_ai_fn g_orig_npc_ai = NULL;

static void npc_ai_detour(void *this) {
    if (!this) return;
    const int type = get_npc_type(this);
    const int base = terraria_npc_id_get_count();
    const int nid = type - base;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (nid < 0 || nid >= (int) count) {
        /* 原版 NPC：超快速旁路，直接调用原函数 */
        g_orig_npc_ai(this);
        return;
    }

    terraria_npc_handle_t **pp = tefstd_vector_at(&g_terraria_npc_registry, (size_t) nid);
    if (!pp || !*pp) {
        g_orig_npc_ai(this);
        return;
    }
    terraria_npc_handle_t *h = *pp;
    /* 先跑原版/自定义 AI，再按推进后的 ai[1] 做中点代打与救援/捕捉维护。 */
    npc_ai_callbacks *callbacks = find_ai_callbacks(h);
    const bool run_ai = !callbacks || !callbacks->pre || callbacks->pre(h, this);
    if (run_ai && (!h->npc_ops.ai || h->ai_after_vanilla))
        g_orig_npc_ai(this);
    if (run_ai && h->npc_ops.ai)
        invoke_custom_ai(h, this);
    if (callbacks && callbacks->post)
        callbacks->post(h, this);
    town_npc_swing(h, this);
    npc_extra_ai_post(h, this);
}
#endif

/* 自定义城镇 NPC 的近战挥击代打：原版 AI_007 的攻击执行段（伤害/判定
 * 矩形）按原版 type 硬编码，自定义 type 落到全 else 是 0 伤害 0 矩形。
 * 入口与帧动画都由 NPCID.Sets 驱动（见 npc_town_sync_attack_sets），
 * 命中由内核在挥击中点补一次（矩形简化为身前 32x32，不做视线检查）。
 * TODO: 复刻原版 GetSwingStats 的摆动曲线与 CanHit 视线过滤。 */
/* 按参数类型名挑选重载（Point/Vector2 重载参数个数相同）。 */
static patch_handle_t method_with_first_type(patch_handle_t cls,
                                            const char *name, int count,
                                            const char *first_type) {
    if (!patchlib_is_valid(cls))
        return PATCH_NULL;
    tefstd_vector_t methods;
    tefstd_vector_init(&methods, sizeof(patch_handle_t));
    if (!patchlib_type_get_methods(cls, true, &methods))
        return PATCH_NULL;
    patch_handle_t found = PATCH_NULL;
    for (size_t i = 0; i < methods.size && !found; ++i) {
        patch_handle_t m = *(patch_handle_t *)tefstd_vector_at(&methods, i);
        if (!patchlib_is_valid(m) || !patchlib_method_get_name(m) ||
            strcmp(patchlib_method_get_name(m), name) != 0 ||
            patchlib_method_get_param_count(m) != count)
            continue;
        patch_method_signature_t sig;
        if (!patchlib_method_get_signature(m, &sig))
            continue;
        patch_handle_t t0 = sig.arg_type_handles.size
                ? *(patch_handle_t *)tefstd_vector_at(&sig.arg_type_handles, 0)
                : PATCH_NULL;
        const char *tn = patchlib_is_valid(t0) ? patchlib_type_get_name(t0) : NULL;
        if (tn && strcmp(tn, first_type) == 0)
            found = m;
        patchlib_method_signature_free(&sig);
    }
    for (size_t i = 0; i < methods.size; ++i) {
        patch_handle_t m = *(patch_handle_t *)tefstd_vector_at(&methods, i);
        if (m != found && patchlib_is_valid(m))
            patchlib_free(m);
    }
    tefstd_vector_destroy(&methods);
    return found;
}

static void town_npc_swing(terraria_npc_handle_t *h, patch_handle_t this) {
    if (!h || !patchlib_is_valid(this))
        return;
    terraria_npc_town_attack_t atk;
    if (!npc_town_attack_stats(h, &atk) || atk.damage <= 0 || atk.attack_time <= 0)
        return;

    /* 惰性解析字段/方法 */
    static patch_handle_t f_swing_ai = PATCH_NULL;         /* NPC.ai */
    static patch_handle_t f_swing_friendly = PATCH_NULL;   /* NPC.friendly */
    static patch_handle_t f_swing_damage = PATCH_NULL;      /* NPC.damage */
    static patch_handle_t f_swing_dont_hurt = PATCH_NULL;   /* NPC.dontTakeDamage */
    static patch_handle_t f_swing_net_update = PATCH_NULL;  /* NPC.netUpdate */
    static patch_handle_t f_swing_pos = PATCH_NULL;         /* Entity.position */
    static patch_handle_t f_swing_width = PATCH_NULL;       /* Entity.width */
    static patch_handle_t f_swing_height = PATCH_NULL;      /* Entity.height */
    static patch_handle_t f_swing_npcs = PATCH_NULL;        /* Main.npc */
    static patch_handle_t f_swing_net_mode = PATCH_NULL;    /* Main.netMode */
    static patch_handle_t f_swing_who = PATCH_NULL, f_swing_no_tile = PATCH_NULL;
    static patch_handle_t m_strike = PATCH_NULL;            /* StrikeNPCNoInteraction */
    static patch_handle_t m_swing_damage = PATCH_NULL, m_can_hit = PATCH_NULL;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        f_swing_ai = patchlib_type_get_field(npc_class, "ai");
        f_swing_friendly = patchlib_type_get_field(npc_class, "friendly");
        f_swing_damage = patchlib_type_get_field(npc_class, "damage");
        f_swing_dont_hurt = patchlib_type_get_field(npc_class, "dontTakeDamage");
        f_swing_net_update = patchlib_type_get_field(npc_class, "netUpdate");
        f_swing_pos = patchlib_type_get_field(npc_class, "position");
        f_swing_width = patchlib_type_get_field(npc_class, "width");
        f_swing_height = patchlib_type_get_field(npc_class, "height");
        m_strike = patchlib_type_get_method_by_param_count(
                npc_class, "StrikeNPCNoInteraction", 3);
        m_swing_damage = patchlib_type_get_method_by_param_count(
                npc_class, "GetAttackDamage_ForTownNPC", 1);
        f_swing_who = patchlib_type_get_field(npc_class, "whoAmI");
        f_swing_no_tile = patchlib_type_get_field(npc_class, "noTileCollide");
        patch_handle_t collision = patchlib_type_get_type("Terraria", "Collision");
        m_can_hit = method_with_first_type(collision, "CanHit", 6, "Vector2");
        patchlib_free(collision);
        patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
        if (patchlib_is_valid(main_cls)) {
            f_swing_npcs = patchlib_type_get_field(main_cls, "npc");
            f_swing_net_mode = patchlib_type_get_field(main_cls, "netMode");
            patchlib_free(main_cls);
        }
    }
    if (!patchlib_is_valid(f_swing_ai) || !patchlib_is_valid(f_swing_friendly) ||
        !patchlib_is_valid(f_swing_damage) ||
        !patchlib_is_valid(f_swing_dont_hurt) || !patchlib_is_valid(f_swing_pos) ||
        !patchlib_is_valid(f_swing_width) || !patchlib_is_valid(f_swing_height) ||
        !patchlib_is_valid(f_swing_npcs) || !patchlib_is_valid(m_strike))
        return;

    /* 客机不代打（与原版执行段一致） */
    if (patchlib_is_valid(f_swing_net_mode)) {
        int net_mode = 0;
        patchlib_field_get_value(f_swing_net_mode, PATCH_NULL, &net_mode);
        if (net_mode == 1)
            return;
    }

    /* 只在挥击中点（ai[1] == time/2）打一次 */
    float ai0 = 0.0f, ai1 = 0.0f;
    {
        patch_handle_t ai_arr = PATCH_NULL;
        patchlib_field_get_value(f_swing_ai, this, &ai_arr);
        if (!patchlib_is_valid(ai_arr))
            return;
        patchlib_array_at(ai_arr, 0, &ai0);
        patchlib_array_at(ai_arr, 1, &ai1);
        patchlib_free(ai_arr);
    }
    if (ai0 != 15.0f)
        return;
    const int half = atk.attack_time / 2;
    if (half < 1 || (int) ai1 != half)
        return;

    /* 原版 32x32 武器的 GetSwingStats + TweakSwingStats 判定矩形。 */
    float pos[2] = {0.0f, 0.0f};
    int width = 0, height = 0, self_who = -1;
    patchlib_field_get_value(f_swing_pos, this, pos);
    patchlib_field_get_value(f_swing_width, this, &width);
    patchlib_field_get_value(f_swing_height, this, &height);
    if (patchlib_is_valid(f_swing_who))
        patchlib_field_get_value(f_swing_who, this, &self_who);
    if (width <= 0 || height <= 0)
        return;
    int sprite_dir = 0;
    if (patchlib_is_valid(f_sprite_direction))
        patchlib_field_get_value(f_sprite_direction, this, &sprite_dir);
    if (sprite_dir != -1)
        sprite_dir = 1;

    const int sw = 32, sh = 32;
    const double swing_max = (double) atk.attack_time * 2.0;
    const double swing_cur = ai1;
    const float center_x = pos[0] + (float) width * 0.5f;
    int rx = 0, ry = 0, rw = sw, rh = sh;
    if (swing_cur < swing_max * 0.333) {
        rx = (int) (center_x + (sw * 0.5f - 10.0f) * (float) sprite_dir);
        ry = (int) (pos[1] + 24.0f);
        if (sprite_dir == -1) rx -= sw;
        ry -= sh;
        if (sprite_dir == -1) rx -= (int) ((double) rw * 1.4 - rw);
        rw = (int) ((double) rw * 1.4);
        ry += (int) ((double) rh * 0.5);
        rh = (int) ((double) rh * 1.1);
    } else if (swing_cur < swing_max * 0.666) {
        rx = (int) (center_x + (sw * 0.5f - 10.0f) * (float) sprite_dir);
        ry = (int) (pos[1] + 10.0f);
        if (sprite_dir == -1) rx -= sw;
        ry -= sh;
    } else {
        rx = (int) (center_x - (sw * 0.5f - 6.0f) * (float) sprite_dir);
        ry = (int) (pos[1] + 10.0f);
        if (sprite_dir == -1) rx -= sw;
        ry -= sh;
        if (sprite_dir == 1) rx -= (int) ((double) rw * 1.2);
        rw *= 2;
        ry -= (int) ((double) rh * 1.4 - rh);
        rh = (int) ((double) rh * 1.4);
    }

    int dmg = atk.damage;
    if (patchlib_is_valid(m_swing_damage)) {
        float base_dmg = (float) atk.damage;
        int scaled = 0;
        void *dargs[] = {&base_dmg};
        if (patchlib_method_invoke_args(m_swing_damage, this, &scaled, dargs) && scaled > 0)
            dmg = scaled;
    }

    patch_handle_t npcs = PATCH_NULL;
    patchlib_field_get_value(f_swing_npcs, PATCH_NULL, &npcs);
    if (!patchlib_is_valid(npcs))
        return;
    const size_t count = patchlib_array_length(npcs);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t victim = PATCH_NULL;
        if (!patchlib_array_at(npcs, i, &victim) || !patchlib_is_valid(victim))
            continue;
        bool active = false, friendly = false, dont_hurt = false, no_tile = false;
        int v_damage = 0, victim_who = -1;
        patchlib_field_get_value(f_active, victim, &active);
        if (!active) { patchlib_free(victim); continue; }
        if (patchlib_is_valid(f_swing_who))
            patchlib_field_get_value(f_swing_who, victim, &victim_who);
        patchlib_field_get_value(f_swing_friendly, victim, &friendly);
        patchlib_field_get_value(f_swing_damage, victim, &v_damage);
        patchlib_field_get_value(f_swing_dont_hurt, victim, &dont_hurt);
        if (victim_who == self_who || friendly || v_damage <= 0 || dont_hurt) {
            patchlib_free(victim);
            continue;
        }
        float v_pos[2] = {0.0f, 0.0f};
        int v_width = 0, v_height = 0;
        patchlib_field_get_value(f_swing_pos, victim, v_pos);
        patchlib_field_get_value(f_swing_width, victim, &v_width);
        patchlib_field_get_value(f_swing_height, victim, &v_height);
        const bool intersect = v_pos[0] < rx + rw && v_pos[0] + v_width > rx &&
                               v_pos[1] < ry + rh && v_pos[1] + v_height > ry;
        if (intersect && patchlib_is_valid(f_swing_no_tile))
            patchlib_field_get_value(f_swing_no_tile, victim, &no_tile);
        bool los = no_tile;
        if (intersect && !los && patchlib_is_valid(m_can_hit)) {
            float p1[2] = {pos[0], pos[1]}, p2[2] = {v_pos[0], v_pos[1]};
            void *cargs[6] = {p1, &width, &height, p2, &v_width, &v_height};
            if (!patchlib_method_invoke_args(m_can_hit, PATCH_NULL, &los, cargs))
                los = true; /* 封送异常时不误吞正常近战命中 */
        }
        if (intersect && los) {
            float kb = atk.knockback;
            void *strike_args[3] = {&dmg, &kb, &sprite_dir};
            patchlib_method_invoke_args(m_strike, victim, NULL, strike_args);
            if (patchlib_is_valid(f_swing_net_update)) {
                bool net_update = true;
                patchlib_field_set_value(f_swing_net_update, victim, &net_update);
            }
        }
        patchlib_free(victim);
    }
    patchlib_free(npcs);
}

/* NPC.AI() 前置：自定义 NPC 默认跳过原版 AI */
static bool ai_prefix(patch_handle_t this, void **args,
                      const patch_method_signature_t *sig_info, void *result) {
    (void) args;
    (void) sig_info;
    (void) result;
    terraria_npc_handle_t *h = custom_from_instance(this);
    if (!h)
        return false;
    const unsigned depth = g_ai_depth++;
    if (depth < 256)
        g_ai_skipped[depth] = false;
    npc_ai_callbacks *callbacks = find_ai_callbacks(h);
    if (callbacks && callbacks->pre && !callbacks->pre(h, this)) {
        if (depth < 256) {
            g_ai_skipped[depth] = true;
            return true;
        }
    }
    if (!h->npc_ops.ai)
        return false;
    if (h->ai_after_vanilla)
        return false;

    invoke_custom_ai(h, this);
    return true;
}

static void ai_postfix(patch_handle_t this, void **args, void *result,
                       const patch_method_signature_t *sig_info) {
    (void) args;
    (void) result;
    (void) sig_info;
    terraria_npc_handle_t *h = custom_from_instance(this);
    if (!h)
        return;
    const unsigned depth = g_ai_depth ? --g_ai_depth : 256;
    const bool skipped = depth < 256 && g_ai_skipped[depth];
    if (!skipped && h->npc_ops.ai && h->ai_after_vanilla)
        invoke_custom_ai(h, this);
    npc_ai_callbacks *callbacks = find_ai_callbacks(h);
    if (callbacks && callbacks->post)
        callbacks->post(h, this);
    town_npc_swing(h, this);
    npc_extra_ai_post(h, this);
}
/**
 * 原版 NPC.FindFrame 的城镇 NPC 分支是一张硬编码 switch（case 140..684
 * 等原版 type），自定义 type 匹配不到任何 case：
 *   · spriteDirection 停在初始 -1（贴图默认朝左）→ 永远朝左、反方向行走；
 *   · frameCounter / frame 不推进 → 移动时原地滑步。
 * 这里在 FindFrame 之后按原版“通用城镇 NPC”（向导/商人一类标准帧表）
 * 的分支补齐（NPC.cs FindFrame 落地分支）：
 *   · 落地时 spriteDirection 跟随 direction；
 *   · 静止用 0 号帧；移动从 2 号帧起按速度推进，循环到 npcFrameCount - ExtraFramesCount；
 *   · 坐椅子（ai[0]=5）固定 num60-3 坐姿帧；待机小动作（ai[0]=2）0 与
 *     num60-1 交替；近战挥击（ai[0]=15）按 AttackTime 进度取攻击帧；
 *   · 与玩家聊天（ai[0]=3/4）与居民寒暄（ai[0]=16/17）按原版时间轴播帧并冒气泡。
 * 其余状态（20-22 等）原版对通用类型不改帧，保持待机即一致。
 */
/* 城镇寒暄表情气泡：WorldUIAnchor 与 EmoteBubble 均为托管类。 */
static patch_handle_t f_anchor_type = PATCH_NULL, f_anchor_entity = PATCH_NULL;
static patch_handle_t m_anchor_ctor = PATCH_NULL;
static patch_handle_t m_new_bubble = PATCH_NULL, m_new_bubble_npc = PATCH_NULL;
static patch_handle_t f_local_ai = PATCH_NULL;
static patch_handle_t m_rand_next = PATCH_NULL;
static bool g_emote_resolved = false;

static void ensure_emote_api(void) {
    if (g_emote_resolved)
        return;
    g_emote_resolved = true;
    patch_handle_t anchor = patchlib_type_get_type("Terraria.GameContent.UI",
                                                   "WorldUIAnchor");
    patch_handle_t emote = patchlib_type_get_type("Terraria.GameContent.UI",
                                                  "EmoteBubble");
    if (patchlib_is_valid(anchor)) {
        f_anchor_type = patchlib_type_get_field(anchor, "type");
        f_anchor_entity = patchlib_type_get_field(anchor, "entity");
        m_anchor_ctor = patchlib_type_get_method_by_param_count(anchor, ".ctor", 0);
        patchlib_free(anchor);
    }
    if (patchlib_is_valid(emote)) {
        m_new_bubble = patchlib_type_get_method_by_param_count(emote, "NewBubble", 3);
        m_new_bubble_npc = patchlib_type_get_method_by_param_count(
                emote, "NewBubbleNPC", 3);
        patchlib_free(emote);
    }
    f_local_ai = patchlib_type_get_field(npc_class, "localAI");
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    if (patchlib_is_valid(main_cls)) {
        f_main_rand = patchlib_type_get_field(main_cls, "rand");
        patchlib_free(main_cls);
    }
    if (patchlib_is_valid(f_main_rand)) {
        patch_handle_t rand_type = patchlib_field_get_type_handle(f_main_rand);
        if (patchlib_is_valid(rand_type)) {
            m_rand_next = patchlib_type_get_method_by_param_count(rand_type, "Next", 1);
            patchlib_free(rand_type);
        }
    }
}

static patch_handle_t make_entity_anchor(patch_handle_t entity) {
    ensure_emote_api();
    if (!patchlib_is_valid(m_anchor_ctor) || !patchlib_is_valid(f_anchor_type) ||
        !patchlib_is_valid(f_anchor_entity))
        return PATCH_NULL;
    patch_handle_t obj = PATCH_NULL;
    if (!patchlib_constructor_invoke(m_anchor_ctor, &obj, NULL) || !obj) {
        patchlib_free(obj);
        return PATCH_NULL;
    }
    int entity_type = 0; /* WorldUIAnchor.AnchorType.Entity */
    patchlib_field_set_value(f_anchor_type, obj, &entity_type);
    patchlib_field_set_value(f_anchor_entity, obj, &entity);
    return obj;
}

static void emit_bubble(int emoticon, patch_handle_t entity, int time) {
    patch_handle_t a = make_entity_anchor(entity);
    if (a && patchlib_is_valid(m_new_bubble)) {
        void *args[] = {&emoticon, &a, &time};
        patchlib_method_invoke_args(m_new_bubble, PATCH_NULL, NULL, args);
    }
    patchlib_free(a);
}

static void emit_npc_bubble(patch_handle_t anchor_entity, int time,
                            patch_handle_t other_entity) {
    patch_handle_t a = make_entity_anchor(anchor_entity);
    patch_handle_t b = other_entity ? make_entity_anchor(other_entity) : PATCH_NULL;
    if (a && patchlib_is_valid(m_new_bubble_npc)) {
        void *args[] = {&a, &time, &b};
        patchlib_method_invoke_args(m_new_bubble_npc, PATCH_NULL, NULL, args);
    }
    patchlib_free(a);
    patchlib_free(b);
}

static int rand_next(int max_value) {
    ensure_emote_api();
    int result = 0;
    if (max_value <= 0 || !patchlib_is_valid(m_rand_next) ||
        !patchlib_is_valid(f_main_rand))
        return 0;
    patch_handle_t rand_obj = PATCH_NULL;
    patchlib_field_get_value(f_main_rand, PATCH_NULL, &rand_obj);
    if (patchlib_is_valid(rand_obj)) {
        void *args[] = {&max_value};
        patchlib_method_invoke_args(m_rand_next, rand_obj, &result, args);
        patchlib_free(rand_obj);
    }
    return result;
}

static float array_float_at(patch_handle_t arr, size_t index) {
    float value = 0.0f;
    if (patchlib_is_valid(arr) && index < patchlib_array_length(arr))
        patchlib_array_at(arr, index, &value);
    return value;
}

static patch_handle_t get_main_npc_at(int index) {
    patch_handle_t npcs = PATCH_NULL, npc = PATCH_NULL;
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t f_npcs = patchlib_is_valid(main_cls)
            ? patchlib_type_get_field(main_cls, "npc") : PATCH_NULL;
    if (patchlib_is_valid(f_npcs))
        patchlib_field_get_value(f_npcs, PATCH_NULL, &npcs);
    if (patchlib_is_valid(npcs) && index >= 0 &&
        (size_t) index < patchlib_array_length(npcs))
        patchlib_array_at(npcs, (size_t) index, &npc);
    patchlib_free(npcs);
    patchlib_free(f_npcs);
    patchlib_free(main_cls);
    return npc;
}

static void spawn_chat3_bubbles(patch_handle_t this, float ai2, int num94, int num95) {
    if (num94 == -1 && num95 == -1)
        return;
    patch_handle_t other = get_main_npc_at((int) ai2);
    if (!patchlib_is_valid(other)) {
        patchlib_free(other);
        return;
    }
    bool other_talk = false;
    if (patchlib_is_valid(other) && patchlib_is_valid(m_can_talk))
        patchlib_method_invoke_args(m_can_talk, other, &other_talk, NULL);
    if (num94 != -1)
        emit_npc_bubble(this, num94, other);
    if (num95 != -1 && other_talk)
        emit_npc_bubble(other, num95, this);
    patchlib_free(other);
}

/* 原版 ai[0]==16 发起者负责在 40/100/160 帧给双方配对心情气泡。 */
static void spawn_chat16_bubbles(patch_handle_t this, float ai2, double counter) {
    if (counter != 40.0 && counter != 100.0 && counter != 160.0)
        return;
    const int duration = counter == 160.0 ? 75 : 45;
    ensure_emote_api();
    patch_handle_t other = get_main_npc_at((int) ai2);
    patch_handle_t my_lai = PATCH_NULL, other_lai = PATCH_NULL;
    if (patchlib_is_valid(other)) {
        patchlib_field_get_value(f_local_ai, this, &my_lai);
        patchlib_field_get_value(f_local_ai, other, &other_lai);
    }
    if (!patchlib_is_valid(my_lai) || !patchlib_is_valid(other_lai)) {
        patchlib_free(my_lai);
        patchlib_free(other_lai);
        patchlib_free(other);
        return;
    }

    const int num99 = (int) array_float_at(my_lai, 2);
    const int num100 = (int) array_float_at(my_lai, 3);
    int num101 = (int) array_float_at(other_lai, 3);
    int num102 = (int) array_float_at(other_lai, 2);
    const int num103 = 3 - num99 - num100;
    const int num104 = counter == 40.0 ? 1 : (counter == 100.0 ? 2 : 3);
    const int num105 = 3 - num104;
    int choice = -1, attempts = 0;
    while (choice < 0) {
        attempts++;
        if (attempts >= 100)
            break;
        choice = rand_next(2);
        if (choice == 0 && num102 >= num100) choice = -1;
        if (choice == 1 && num101 >= num99) choice = -1;
        if (choice == -1 && num105 <= num103) choice = 2;
    }
    if (choice == 0) {
        float v = array_float_at(other_lai, 3) + 1.0f;
        patchlib_array_set(other_lai, 3, &v);
        num101++;
    } else if (choice == 1) {
        float v = array_float_at(other_lai, 2) + 1.0f;
        patchlib_array_set(other_lai, 2, &v);
        num102++;
    }
    static const int emotes[3] = {38, 37, 36};
    int e1 = emotes[rand_next(3)], e2 = e1;
    switch (choice) {
        case 0: e2 = (e1 == 38) ? 37 : (e1 == 37) ? 36 : 38; break;
        case 1: e2 = (e1 == 38) ? 36 : (e1 == 37) ? 38 : 37; break;
        default: break;
    }
    if (num105 == 0) {
        if (num101 >= 2) e1 -= 3;
        if (num102 >= 2) e2 -= 3;
    }
    emit_bubble(e1, this, duration);
    emit_bubble(e2, other, duration);
    patchlib_free(my_lai);
    patchlib_free(other_lai);
    patchlib_free(other);
}

static void find_frame_vanilla_postfix(patch_handle_t this, void **args, void *result,
                               const patch_method_signature_t *sig_info) {
    (void) args;
    (void) result;
    (void) sig_info;
    if (!this)
        return;
    terraria_npc_handle_t *h = custom_from_instance(this);
    if (!h)
        return;

    if (!g_frame_fields_resolved) {
        g_frame_fields_resolved = true;
        f_direction = patchlib_type_get_field(npc_class, "direction");
        f_sprite_direction = patchlib_type_get_field(npc_class, "spriteDirection");
        f_npc_velocity = patchlib_type_get_field(npc_class, "velocity");
        f_frame = patchlib_type_get_field(npc_class, "frame");
        f_frame_counter = patchlib_type_get_field(npc_class, "frameCounter");
        f_npc_ai = patchlib_type_get_field(npc_class, "ai");
        patch_handle_t pid = patchlib_type_get_type("Terraria.ID", "NPCID");
        if (patchlib_is_valid(pid)) {
            patch_handle_t sets = patchlib_type_get_inner_type(pid, "Sets");
            if (patchlib_is_valid(sets)) {
                f_extra_frames_count =
                        patchlib_type_get_field(sets, "ExtraFramesCount");
                f_attack_frame_count =
                        patchlib_type_get_field(sets, "AttackFrameCount");
                f_attack_time =
                        patchlib_type_get_field(sets, "AttackTime");
                patchlib_free(sets);
            }
            patchlib_free(pid);
        }
        patch_handle_t can_talk_prop = patchlib_type_get_property(npc_class,
                                                                 "CanTalk");
        if (patchlib_is_valid(can_talk_prop)) {
            m_can_talk = patchlib_property_get_get_method(can_talk_prop);
            patchlib_free(can_talk_prop);
        }
        if (!patchlib_is_valid(f_direction) ||
            !patchlib_is_valid(f_sprite_direction) ||
            !patchlib_is_valid(f_npc_velocity) ||
            !patchlib_is_valid(f_frame) || !patchlib_is_valid(f_frame_counter)) {
            TEKLOG_DEBUG("npc: FindFrame 兜底字段缺失，自定义城镇 NPC "
                        "朝向/走帧不可用");
            return;
        }
    }

    /* 只处理城镇 AI（aiStyle == 7）的自定义 NPC；其余类型若注册了
     * auto_facing，则只做朝向翻转（帧动画仍由 Mod 自己负责）。 */
    int ai_style = 0;
    if (!patchlib_is_valid(f_ai_style)) return;
    patchlib_field_get_value(f_ai_style, this, &ai_style);
    if (ai_style != 7) {
        if (!h->auto_facing)
            return;
        int direction = 0;
        patchlib_field_get_value(f_direction, this, &direction);
        if (direction == 1 || direction == -1) {
            int sprite_dir = direction;
            patchlib_field_set_value(f_sprite_direction, this, &sprite_dir);
        }
        return;
    }

    /* 空中：原版分支同样不改帧/朝向 */
    float v[2] = {0.0f, 0.0f};
    patchlib_field_get_value(f_npc_velocity, this, v);
    if (v[1] != 0.0f)
        return;

    /* 朝向翻转：direction ±1 → spriteDirection ±1 */
    int direction = 0;
    patchlib_field_get_value(f_direction, this, &direction);
    if (direction == 1 || direction == -1) {
        int sprite_dir = direction;
        patchlib_field_set_value(f_sprite_direction, this, &sprite_dir);
    }

    /* Rectangle frame：X,Y,Width,Height；Height 即单帧高度 */
    int frame[4] = {0, 0, 0, 0};
    patchlib_field_get_value(f_frame, this, frame);
    const int frame_h = frame[3];
    if (frame_h <= 0)
        return;

    double counter = 0.0;
    patchlib_field_get_value(f_frame_counter, this, &counter);

    const int type = get_npc_type(this);
    int total = 0;
    if (patchlib_is_valid(f_npc_frame_count) && type >= 0) {
        patch_handle_t frames = PATCH_NULL;
        patchlib_field_get_value(f_npc_frame_count, NULL, &frames);
        if (patchlib_is_valid(frames) &&
            (size_t) type < patchlib_array_length(frames))
            patchlib_array_at(frames, (size_t) type, &total);
        if (patchlib_is_valid(frames))
            patchlib_free(frames);
    }
    if (total <= 0)
        return;

    /* ai[0] 驱动的特殊状态（原版 FindFrame 通用城镇分支，NPC.cs）。
     * 坐姿（ai[0]=20..22）原版对通用类型本就不改帧，保持待机即一致。 */
    float ai0 = 0.0f, ai1 = 0.0f;
    if (patchlib_is_valid(f_npc_ai)) {
        patch_handle_t ai_arr = PATCH_NULL;
        patchlib_field_get_value(f_npc_ai, this, &ai_arr);
        if (patchlib_is_valid(ai_arr)) {
            patchlib_array_at(ai_arr, 0, &ai0);
            patchlib_array_at(ai_arr, 1, &ai1);
            patchlib_free(ai_arr);
        }
    }

    int attack_frames = 0, attack_time = -1;
    if (patchlib_is_valid(f_attack_frame_count) && type >= 0) {
        patch_handle_t arr = PATCH_NULL;
        patchlib_field_get_value(f_attack_frame_count, NULL, &arr);
        if (patchlib_is_valid(arr) && (size_t) type < patchlib_array_length(arr))
            patchlib_array_at(arr, (size_t) type, &attack_frames);
        if (patchlib_is_valid(arr)) patchlib_free(arr);
    }
    if (patchlib_is_valid(f_attack_time) && type >= 0) {
        patch_handle_t arr = PATCH_NULL;
        patchlib_field_get_value(f_attack_time, NULL, &arr);
        if (patchlib_is_valid(arr) && (size_t) type < patchlib_array_length(arr))
            patchlib_array_at(arr, (size_t) type, &attack_time);
        if (patchlib_is_valid(arr)) patchlib_free(arr);
    }
    /* num60：普通动画帧与攻击帧的分界（原版 npcFrameCount - AttackFrameCount） */
    const int num60 = total - attack_frames;

    /* 坐在椅子上（ai[0]=5，AI_007 挂进 sittingManager 的状态）：
     * 原版固定取 num60-3 号坐姿帧（637 城镇宠物例外，不适用于自定义）。 */
    if (ai0 == 5.0f && num60 >= 3) {
        frame[1] = frame_h * (num60 - 3);
        counter = 0.0;
        patchlib_field_set_value(f_frame, this, frame);
        patchlib_field_set_value(f_frame_counter, this, &counter);
        return;
    }

    /* 待机小动作（ai[0]=2，AI_007 随机触发）：0 号帧与 num60-1 交替
     * （待机 40 帧后做 5 帧小动作）。 */
    if (ai0 == 2.0f && num60 >= 1) {
        counter += 1.0;
        const int gesture = frame_h * (num60 - 1);
        if (frame[1] / frame_h == num60 - 1 && counter >= 5.0) {
            frame[1] = 0;
            counter = 0.0;
        } else if (frame[1] == 0 && counter >= 40.0) {
            frame[1] = gesture;
            counter = 0.0;
        } else if (frame[1] != 0 && frame[1] != gesture) {
            frame[1] = 0;
            counter = 0.0;
        }
        patchlib_field_set_value(f_frame, this, frame);
        patchlib_field_set_value(f_frame_counter, this, &counter);
        return;
    }

    /* 近战挥击（ai[0]==15）：按 AttackTime 进度取 num60..num60+3 四帧。
     * 未登记攻击帧的贴图（AttackFrameCount < 4）不进该分支。 */
    if (ai0 == 15.0f && attack_frames >= 4 && attack_time > 0) {
        counter += 1.0;
        int num83 = frame[1] / frame_h;
        if ((uint32_t) (num83 - num60) > 3u && num83 != 0) {
            frame[1] = 0;
            counter = 0.0;
        }
        const float num84 = ai1 / (float) attack_time;
        int num85 = 0;
        if (num84 > 0.65f)      num85 = num60;
        else if (num84 > 0.5f)  num85 = num60 + 1;
        else if (num84 > 0.35f) num85 = num60 + 2;
        else if (num84 > 0.0f)  num85 = num60 + 3;
        frame[1] = frame_h * num85;
        patchlib_field_set_value(f_frame, this, frame);
        patchlib_field_set_value(f_frame_counter, this, &counter);
        return;
    }

    int net_mode = 0;
    if (patchlib_is_valid(f_sync_net_mode))
        patchlib_field_get_value(f_sync_net_mode, PATCH_NULL, &net_mode);

    /* 与玩家聊天（CanTalk && ai[0]==3/4）：原版完整时间轴与 70/216/320 表情气泡。 */
    bool can_talk = false;
    if (patchlib_is_valid(m_can_talk))
        patchlib_method_invoke_args(m_can_talk, this, &can_talk, NULL);
    if (can_talk && (ai0 == 3.0f || ai0 == 4.0f) && num60 >= 5 && num60 < total) {
        counter += 1.0;
        const int num91 = frame[1] / frame_h;
        const int num62 = num60 - num91;
        if ((uint32_t) (num62 - 1) > 1u && (uint32_t) (num62 - 4) > 1u &&
            num91 != 0) {
            frame[1] = 0;
            counter = 0.0;
        }
        const bool flag5 = (ai0 == 3.0f);
        int num92 = 0, num93 = 0, num94 = -1, num95 = -1;
        if (counter < 10.0)          num92 = 0;
        else if (counter < 16.0)     num92 = num60 - 5;
        else if (counter < 46.0)     num92 = num60 - 4;
        else if (counter < 60.0)     num92 = num60 - 5;
        else if (counter < 216.0)    num92 = 0;
        else if (counter == 216.0 && net_mode != 1) num94 = 70;
        else if (counter < 286.0)    num92 = (fmod(counter, 12.0) < 6.0) ? num60 - 2 : 0;
        else if (counter < 320.0)    num92 = 0;
        else if (counter != 320.0 || net_mode == 1)
            num92 = (counter < 420.0) ? (fmod(counter, 16.0) < 8.0 ? num60 - 2 : 0) : 0;
        else                         num94 = 100;
        if (counter < 70.0)          num93 = 0;
        else if (counter != 70.0 || net_mode == 1)
            num93 = counter < 160.0 ? (fmod(counter, 16.0) < 8.0 ? num60 - 2 : 0)
                  : counter < 166.0 ? num60 - 5
                  : counter < 186.0 ? num60 - 4
                  : counter < 200.0 ? num60 - 5
                  : counter < 320.0 ? 0
                  : counter < 326.0 ? num60 - 1 : 0;
        else                         num95 = 90;
        if (flag5) {
            float ai2 = 0.0f;
            if (patchlib_is_valid(f_npc_ai)) {
                patch_handle_t ai_arr = PATCH_NULL;
                patchlib_field_get_value(f_npc_ai, this, &ai_arr);
                ai2 = array_float_at(ai_arr, 2);
                patchlib_free(ai_arr);
            }
            spawn_chat3_bubbles(this, ai2, num94, num95);
        }
        frame[1] = frame_h * (flag5 ? num92 : num93);
        if (counter >= 420.0)
            counter = 0.0;
        patchlib_field_set_value(f_frame, this, frame);
        patchlib_field_set_value(f_frame_counter, this, &counter);
        return;
    }

    /* 居民间寒暄（ai[0]=16 发起 / 17 应答）：帧序列与配对心情气泡照抄原版。 */
    if (can_talk && (ai0 == 16.0f || ai0 == 17.0f) && num60 >= 5 && num60 < total) {
        counter += 1.0;
        const int num96 = frame[1] / frame_h;
        const int num62 = num60 - num96;
        if ((uint32_t) (num62 - 1) > 1u && (uint32_t) (num62 - 4) > 1u && num96 != 0) {
            frame[1] = 0;
            counter = 0.0;
        }
        int num97 = 0, num98 = -1;
        if (counter < 10.0)       num97 = 0;
        else if (counter < 16.0)  num97 = num60 - 5;
        else if (counter < 22.0)  num97 = num60 - 4;
        else if (counter < 28.0)  num97 = num60 - 5;
        else if (counter < 34.0)  num97 = num60 - 4;
        else if (counter < 40.0)  num97 = num60 - 5;
        else if (counter == 40.0 && net_mode != 1) num98 = 45;
        else if (counter < 70.0)  num97 = num60 - 4;
        else if (counter < 76.0)  num97 = num60 - 5;
        else if (counter < 82.0)  num97 = num60 - 4;
        else if (counter < 88.0)  num97 = num60 - 5;
        else if (counter < 94.0)  num97 = num60 - 4;
        else if (counter < 100.0) num97 = num60 - 5;
        else if (counter == 100.0 && net_mode != 1) num98 = 45;
        else if (counter < 130.0) num97 = num60 - 4;
        else if (counter < 136.0) num97 = num60 - 5;
        else if (counter < 142.0) num97 = num60 - 4;
        else if (counter < 148.0) num97 = num60 - 5;
        else if (counter < 154.0) num97 = num60 - 4;
        else if (counter < 160.0) num97 = num60 - 5;
        else if (counter != 160.0 || net_mode == 1)
            num97 = counter < 220.0 ? num60 - 4 : (counter < 226.0 ? num60 - 5 : 0);
        if (ai0 == 16.0f && net_mode != 1 && num98 != -1) {
            float ai2 = 0.0f;
            if (patchlib_is_valid(f_npc_ai)) {
                patch_handle_t ai_arr = PATCH_NULL;
                patchlib_field_get_value(f_npc_ai, this, &ai_arr);
                ai2 = array_float_at(ai_arr, 2);
                patchlib_free(ai_arr);
            }
            spawn_chat16_bubbles(this, ai2, counter);
        }
        frame[1] = frame_h * num97;
        if (counter >= 420.0)
            counter = 0.0;
        patchlib_field_set_value(f_frame, this, frame);
        patchlib_field_set_value(f_frame_counter, this, &counter);
        return;
    }

    if (v[0] == 0.0f) {
        /* 待机：0 号帧 */
        frame[1] = 0;
        counter = 0.0;
    } else {
        /* 走路节奏照抄原版通用分支：counter += |vx| * 2 + 1，满 6 进一帧，
         * 从 2 号帧循环到 npcFrameCount - ExtraFramesCount。 */
        counter += (double) (fabsf(v[0]) * 2.0f) + 1.0;
        const int walk_start = frame_h * 2;
        if (frame[1] < walk_start)
            frame[1] = walk_start;
        if (counter > 6.0) {
            frame[1] += frame_h;
            counter = 0.0;
        }
        int extra = 0;
        if (patchlib_is_valid(f_extra_frames_count)) {
            patch_handle_t extras = PATCH_NULL;
            patchlib_field_get_value(f_extra_frames_count, NULL, &extras);
            if (patchlib_is_valid(extras) &&
                (size_t) type < patchlib_array_length(extras))
                patchlib_array_at(extras, (size_t) type, &extra);
            if (patchlib_is_valid(extras))
                patchlib_free(extras);
        }
        if (frame[1] / frame_h >= total - extra)
            frame[1] = walk_start;
    }

    patchlib_field_set_value(f_frame, this, frame);
    patchlib_field_set_value(f_frame_counter, this, &counter);
}

/* ------------------------------------------------------------------ */
/* 生成                                                                */
/* ------------------------------------------------------------------ */

/* 玩家 Update_NPCCollision 会做 npcTypeNoAggro[Main.npc[i].type]；
 * 玩家实例可能在 Main.Initialize 之后被重新创建，长度又回到 697。
 * 生成前对本地玩家补一次，避免每帧抛异常导致玩家不能移动。 */
static void ensure_local_player_aggro_array(void) {
    static patch_handle_t f_main = PATCH_NULL, f_players = PATCH_NULL;
    static patch_handle_t f_my = PATCH_NULL, f_no_aggro = PATCH_NULL;
    if (f_main == PATCH_NULL) {
        f_main = patchlib_type_get_type("Terraria", "Main");
        patch_handle_t pcls = patchlib_type_get_type("Terraria", "Player");
        if (patchlib_is_valid(f_main)) {
            f_players = patchlib_type_get_field(f_main, "player");
            f_my = patchlib_type_get_field(f_main, "myPlayer");
        }
        if (patchlib_is_valid(pcls))
            f_no_aggro = patchlib_type_get_field(pcls, "npcTypeNoAggro");
        if (patchlib_is_valid(pcls)) patchlib_free(pcls);
    }
    if (!patchlib_is_valid(f_players) || !patchlib_is_valid(f_my) ||
        !patchlib_is_valid(f_no_aggro))
        return;

    int my = 0;
    patchlib_field_get_value(f_my, NULL, &my);
    patch_handle_t players = PATCH_NULL;
    patchlib_field_get_value(f_players, NULL, &players);
    if (!patchlib_is_valid(players)) return;
    patch_handle_t player = PATCH_NULL;
    if (patchlib_array_at(players, (size_t) my, &player) && player) {
        patch_handle_t arr = PATCH_NULL;
        patchlib_field_get_value(f_no_aggro, player, &arr);
        const int base = terraria_npc_id_get_count();
        const int need = base + (int) tefstd_vector_size(&g_terraria_npc_registry);
        if (patchlib_is_valid(arr)) {
            const size_t len = patchlib_array_length(arr);
            TEKLOG_DEBUG("npc spawn: player npcTypeNoAggro len=%zu (need=%d)",
                         len, need);
            if ((int) len < need) {
                patch_handle_t bigger =
                        patchlib_array_resize(arr, (size_t) need, NULL);
                if (patchlib_is_valid(bigger)) {
                    patchlib_field_set_value(f_no_aggro, player, &bigger);
                    patchlib_free(bigger);
                    TEKLOG_DEBUG("npc spawn: npcTypeNoAggro grown -> %d", need);
                }
            }
            patchlib_free(arr);
        }
        patchlib_free(player);
    }
    patchlib_free(players);
}

int terraria_npc_manager_drop_item(const int item_id, const float x,
                                  const float y, const int count) {
    if (item_id <= 0) return -1;

    const int stack = count > 0 ? count : 1;

#if defined(__ANDROID__)
    /* 手机端 il2cpp 的 Nullable<Vector2> 走 libffi 时结构体布局不可靠，
     * 会把后面的 modifier / noBroadcast 挤错位，托管侧拿到野指针后崩溃。
     * 改用全标量的旧版重载（PE 独有）：
     *   NewItem(int X, int Y, int Width, int Height, int Type,
     *           int Stack, bool noBroadcast, int pfix, NewItemOwnership) */
    static patch_handle_t m_legacy_new_item = PATCH_NULL;
    if (!patchlib_is_valid(m_legacy_new_item)) {
        patch_handle_t cls = patchlib_type_get_type("Terraria", "Item");
        if (patchlib_is_valid(cls)) {
            /* 9 参有两个重载，用第一个参数名 "X" 挑出旧版 */
            const char *names[9] = {"X", NULL, NULL, NULL, NULL,
                                    NULL, NULL, NULL, NULL};
            patch_handle_t m = patchlib_type_get_method_by_param_names(
                    cls, "NewItem", 9, names);
            if (!patchlib_is_valid(m))
                m = patchlib_type_get_method_by_param_count(cls, "NewItem", 9);
            if (patchlib_is_valid(m)) {
                patch_method_signature_t sig;
                if (patchlib_method_get_signature(m, &sig)) {
                    const patch_type_t *t0 = tefstd_vector_at(&sig.arg_types, 0);
                    const int t0v = t0 ? (int) *t0 : -1;
                    patchlib_method_signature_free(&sig);
                    if (t0v == PATCH_INT32)
                        m_legacy_new_item = m;
                    else
                        TEKLOG_ERROR("npc drop: NewItem(9) arg0 type=%d (want INT32)",
                                     t0v);
                }
            }
            patchlib_free(cls);
        }
        if (!patchlib_is_valid(m_legacy_new_item)) {
            TEKLOG_ERROR("npc drop: legacy Item.NewItem(9) not found");
            return -1;
        }
    }

    int x_arg = (int) x;
    int y_arg = (int) y;
    int width = 0;
    int height = 0;
    int type = item_id;
    int st = stack;
    bool no_broadcast = false;
    int prefix = 0;
    int ownership = 0;  /* NewItemOwnership.None */
    void *args[9] = {&x_arg, &y_arg, &width,      &height,
                     &type,  &st,    &no_broadcast, &prefix, &ownership};
    int result = -1;
    TEKLOG_DEBUG("npc drop: invoke legacy NewItem item=%d x%d at (%d,%d)",
                 item_id, stack, x_arg, y_arg);
    const bool ok = patchlib_method_invoke_args(m_legacy_new_item, PATCH_NULL,
                                                &result, args);
    TEKLOG_DEBUG("npc drop: item=%d x%d at (%.0f,%.0f) -> ok=%d index=%d", item_id,
                stack, x, y, (int) ok, result);
    return ok ? result : -1;
#else
    static patch_handle_t m_new_item = PATCH_NULL;
    static patch_handle_t src_cls = PATCH_NULL;
    if (!patchlib_is_valid(m_new_item)) {
        patch_handle_t cls = patchlib_type_get_type("Terraria", "Item");
        if (patchlib_is_valid(cls)) {
            /* 用 12 参重载，避免和 9 参 (X,Y,W,H,...) 重载混淆：
             * (IEntitySource, X, Y, W, H, type, stack, noBroadcast,
             *  prefix, NewItemOwnership, Vector2?, NewItemModifier) */
            m_new_item = patchlib_type_get_method_by_param_count(cls, "NewItem", 12);
            patchlib_free(cls);
        }
        if (!patchlib_is_valid(m_new_item)) {
            TEKLOG_ERROR("npc drop: Item.NewItem(12) not found");
            return -1;
        }
    }
    if (!patchlib_is_valid(src_cls)) {
        /* EntitySource_Loot 没有无参构造，用 EntitySource_SpawnNPC（隐式无参） */
        src_cls = patchlib_type_get_type("Terraria.DataStructures",
                                         "EntitySource_SpawnNPC");
        if (!patchlib_is_valid(src_cls)) {
            TEKLOG_ERROR("npc drop: EntitySource_SpawnNPC not found");
            return -1;
        }
    }

    patch_handle_t source = patchlib_type_new_instance(src_cls);
    int xi_arg = (int) x;
    int yi_arg = (int) y;
    int w = 0;
    int h = 0;
    int type = item_id;
    int st = stack;
    bool no_broadcast = false;
    int prefix = 0;
    int ownership = 0;                 /* NewItemOwnership.None */
    unsigned char velocity[16] = {0};  /* Nullable<Vector2> = null */
    void *modifier = NULL;

    void *args[12] = {&source, &xi_arg, &yi_arg, &w,        &h,        &type,
                      &st,     &no_broadcast, &prefix, &ownership, velocity,
                      &modifier};
    int result = -1;
    TEKLOG_DEBUG("npc drop: invoke NewItem(12) item=%d x%d at (%.0f,%.0f)",
                 item_id, stack, x, y);
    const bool ok = patchlib_method_invoke_args(m_new_item, PATCH_NULL, &result, args);
    TEKLOG_DEBUG("npc drop: item=%d x%d at (%.0f,%.0f) -> ok=%d index=%d", item_id,
                stack, x, y, (int) ok, result);
    if (patchlib_is_valid(source)) patchlib_free(source);
    return ok ? result : -1;
#endif
}

static int npc_spawn_with_target(const int runtime_id, const float x,
                                 const float y, const int target_player) {
    TEKLOG_DEBUG("npc spawn: enter id=%d at (%d,%d)", runtime_id, (int) x, (int) y);
    ensure_local_player_aggro_array();
    resize_player_arrays(g_npc_base,
            g_npc_base + (int) tefstd_vector_size(&g_terraria_npc_registry));
    if (runtime_id < 0)
        return -1;

    static patch_handle_t new_npc = PATCH_NULL;
    static patch_handle_t source_cls = PATCH_NULL;
    if (!patchlib_is_valid(new_npc)) {
        patch_handle_t cls = patchlib_type_get_type("Terraria", "NPC");
        if (patchlib_is_valid(cls)) {
            new_npc = patchlib_type_get_method_by_param_count(cls, "NewNPC", 10);
            patchlib_free(cls);
        }
        if (!patchlib_is_valid(new_npc)) {
            TEKLOG_ERROR("npc spawn: NPC.NewNPC(10) not found");
            return -1;
        }
    }
    if (!patchlib_is_valid(source_cls)) {
        source_cls = patchlib_type_get_type("Terraria.DataStructures",
                                            "EntitySource_SpawnNPC");
        if (!patchlib_is_valid(source_cls)) {
            TEKLOG_ERROR("npc spawn: EntitySource_SpawnNPC not found");
            return -1;
        }
    }

    patch_handle_t source = patchlib_type_new_instance(source_cls);
    int xi = (int) x;
    int yi = (int) y;
    int type = runtime_id;
    int start = 0;
    float ai0 = 0.0f, ai1 = 0.0f, ai2 = 0.0f, ai3 = 0.0f;
    int target = target_player;
    void *args[10] = {&source, &xi, &yi, &type, &start,
                      &ai0, &ai1, &ai2, &ai3, &target};
    int result = -1;
    const bool ok = patchlib_method_invoke_args(new_npc, PATCH_NULL, &result, args);
    TEKLOG_DEBUG("npc spawn: id=%d at (%d,%d) -> ok=%d index=%d", runtime_id,
                xi, yi, (int) ok, result);

    if (patchlib_is_valid(source)) patchlib_free(source);
    if (!ok)
        return -1;
    return result;
}

int terraria_npc_manager_spawn(const int runtime_id, const float x,
                               const float y) {
    return npc_spawn_with_target(runtime_id, x, y, 255);
}

/* ------------------------------------------------------------------ */
/* 自然生成池                                                          */
/* ------------------------------------------------------------------ */

typedef struct npc_spawn_context_t {
    patch_handle_t player;
    bool day;
    bool surface;
    bool underground;
    bool cavern;
    bool underworld;
    bool desert, snow, jungle, ocean, mushroom;
    bool hallow, corruption, crimson, meteor, dungeon;
} npc_spawn_context_t;

static bool player_zone(patch_handle_t player, const char *name) {
    patch_handle_t cls = patchlib_type_get_type("Terraria", "Player");
    patch_handle_t field = patchlib_is_valid(cls)
            ? patchlib_type_get_field(cls, name) : PATCH_NULL;
    bool value = false;
    if (patchlib_is_valid(field))
        patchlib_field_get_value(field, player, &value);
    patchlib_free(field);
    patchlib_free(cls);
    return value;
}

static bool npc_spawn_conditions_match(const terraria_npc_handle_t *h,
                                       const npc_spawn_context_t *ctx) {
    if (h->spawn_time) {
        const uint32_t current = ctx->day ? TEF_NPC_SPAWN_DAY : TEF_NPC_SPAWN_NIGHT;
        if (!(h->spawn_time & current)) return false;
    }
    if (h->spawn_depth) {
        uint32_t current = 0;
        if (ctx->surface) current |= TEF_NPC_SPAWN_SURFACE;
        if (ctx->underground) current |= TEF_NPC_SPAWN_UNDERGROUND;
        if (ctx->cavern) current |= TEF_NPC_SPAWN_CAVERN;
        if (ctx->underworld) current |= TEF_NPC_SPAWN_UNDERWORLD;
        if (!(h->spawn_depth & current)) return false;
    }
    if (h->spawn_biomes) {
        uint32_t current = 0;
        if (ctx->desert) current |= TEF_NPC_SPAWN_DESERT;
        if (ctx->snow) current |= TEF_NPC_SPAWN_SNOW;
        if (ctx->jungle) current |= TEF_NPC_SPAWN_JUNGLE;
        if (ctx->ocean) current |= TEF_NPC_SPAWN_OCEAN;
        if (ctx->mushroom) current |= TEF_NPC_SPAWN_MUSHROOM;
        if (ctx->hallow) current |= TEF_NPC_SPAWN_HALLOW;
        if (ctx->corruption) current |= TEF_NPC_SPAWN_CORRUPTION;
        if (ctx->crimson) current |= TEF_NPC_SPAWN_CRIMSON;
        if (ctx->meteor) current |= TEF_NPC_SPAWN_METEOR;
        if (ctx->dungeon) current |= TEF_NPC_SPAWN_DUNGEON;
        /* 森林是没有其他基础群系时的默认环境。 */
        if (!current) current = TEF_NPC_SPAWN_FOREST;
        if (!(h->spawn_biomes & current)) return false;
    }
    if (!npc_extra_spawn_allowed(h))
        return false;
    return !h->npc_ops.can_spawn || h->npc_ops.can_spawn((terraria_npc_handle_t *)h,
                                                          ctx->player);
}

static bool spawn_an_npc_prefix(patch_handle_t this, void **args,
                                const patch_method_signature_t *sig_info,
                                void *result) {
    (void)sig_info; (void)result;
    if (!args || !args[0] || !args[1] || !args[5]) return false;
    int net_mode = 0;
    patchlib_field_get_value(f_sync_net_mode, PATCH_NULL, &net_mode);
    if (net_mode == 1 || tefstd_vector_size(&g_terraria_npc_registry) == 0)
        return false;

    const int target = *(int *)args[5];
    patch_handle_t players = PATCH_NULL;
    patchlib_field_get_value(f_main_players, PATCH_NULL, &players);
    npc_spawn_context_t ctx = {0};
    if (patchlib_is_valid(players) && target >= 0 &&
        (size_t)target < patchlib_array_length(players))
        patchlib_array_at(players, (size_t)target, &ctx.player);
    if (!patchlib_is_valid(ctx.player)) {
        patchlib_free(players);
        return false;
    }
    bool value = false;
    patchlib_field_get_value(f_spawn_day_time, this, &value); ctx.day = value;
    value = false; patchlib_field_get_value(f_spawn_surface, this, &value); ctx.surface = value;
    value = false; patchlib_field_get_value(f_spawn_underground, this, &value); ctx.underground = value;
    value = false; patchlib_field_get_value(f_spawn_cavern, this, &value); ctx.cavern = value;
    value = false; patchlib_field_get_value(f_spawn_ocean, this, &value); ctx.ocean = value;
    ctx.underworld = player_zone(ctx.player, "ZoneUnderworldHeight");
    if (ctx.underworld) { ctx.surface = ctx.underground = ctx.cavern = false; }
    ctx.desert = player_zone(ctx.player, "ZoneDesert");
    ctx.snow = player_zone(ctx.player, "ZoneSnow");
    ctx.jungle = player_zone(ctx.player, "ZoneJungle");
    ctx.ocean = ctx.ocean || player_zone(ctx.player, "ZoneBeach");
    ctx.mushroom = player_zone(ctx.player, "ZoneGlowshroom");
    ctx.hallow = player_zone(ctx.player, "ZoneHallow");
    ctx.corruption = player_zone(ctx.player, "ZoneCorrupt");
    ctx.crimson = player_zone(ctx.player, "ZoneCrimson");
    ctx.meteor = player_zone(ctx.player, "ZoneMeteor");
    ctx.dungeon = player_zone(ctx.player, "ZoneDungeon");

    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    bool *eligible = count ? calloc(count, sizeof(bool)) : NULL;
    if (count && !eligible) {
        patchlib_free(ctx.player);
        patchlib_free(players);
        return false;
    }
    float total = 1.0f; /* 原版 SpawnAnNPC 的回退权重。 */
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **pp = tefstd_vector_at(&g_terraria_npc_registry, i);
        if (pp && *pp && (*pp)->runtime_id >= 0 && (*pp)->spawn_weight > 0.0f &&
            npc_spawn_conditions_match(*pp, &ctx)) {
            eligible[i] = true;
            total += (*pp)->spawn_weight;
        }
    }
    terraria_npc_handle_t *selected = NULL;
    if (total > 1.0f) {
        patch_handle_t random = PATCH_NULL;
        patchlib_field_get_value(f_main_rand, PATCH_NULL, &random);
        /* Main.rand 是 UnifiedRandom，并不继承 System.Random；必须按实际
         * 声明类型查找 NextDouble，否则 Mono 反射会拒绝该目标实例。 */
        patch_handle_t random_cls = patchlib_type_get_type("Terraria.Utilities", "UnifiedRandom");
        patch_handle_t next_double = patchlib_is_valid(random_cls)
                ? patchlib_type_get_method_by_param_count(random_cls, "NextDouble", 0)
                : PATCH_NULL;
        double roll = 0.0;
        if (patchlib_is_valid(random) && patchlib_is_valid(next_double) &&
            patchlib_method_invoke_args(next_double, random, &roll, NULL)) {
            double cursor = roll * total;
            if (cursor >= 1.0) {
                cursor -= 1.0;
                for (size_t i = 0; i < count; ++i) {
                    terraria_npc_handle_t **pp = tefstd_vector_at(&g_terraria_npc_registry, i);
                    if (!eligible[i]) continue;
                    if (cursor < (*pp)->spawn_weight) { selected = *pp; break; }
                    cursor -= (*pp)->spawn_weight;
                }
            }
        }
        patchlib_free(next_double);
        patchlib_free(random_cls);
        patchlib_free(random);
    }

    bool skip = false;
    if (selected) {
        /* 复用已验证的静态 NPC.NewNPC 路径。Spawner.SpawnNPC 的实例
         * runtime-invoke 在桌面 Mono 上会发生目标类型不匹配；NewNPC 同样
         * 设置 spawnNeedsSyncing，返回 TrySpawnAnNPC 后由原版统一同步。 */
        const int x = *(int *)args[0] * 16 + 8;
        const int y = *(int *)args[1] * 16;
        skip = npc_spawn_with_target(selected->runtime_id, (float)x, (float)y,
                                     target) >= 0;
        if (skip)
            TEKLOG_DEBUG("npc natural spawn: type=%d target=%d tile=(%d,%d)",
                        selected->runtime_id, target,
                        *(int *)args[0], *(int *)args[1]);
    }
    free(eligible);
    patchlib_free(ctx.player);
    patchlib_free(players);
    return skip;
}

/* ------------------------------------------------------------------ */
/* 生命周期                                                            */
/* ------------------------------------------------------------------ */

void terraria_npc_manager_init(void) {
    npc_registry_init();
    tefstd_vector_init(&g_ai_callbacks, sizeof(npc_ai_callbacks));
    g_npc_static_inited = false;
    npc_town_init();

    npc_class = patchlib_type_get_type("Terraria", "NPC");
    if (!patchlib_is_valid(npc_class)) {
        TEKLOG_ERROR("npc: Terraria.NPC not found");
        return;
    }

    f_type = patchlib_type_get_field(npc_class, "type");
    f_net_id = patchlib_type_get_field(npc_class, "netID");
    f_life = patchlib_type_get_field(npc_class, "life");
    f_life_max = patchlib_type_get_field(npc_class, "lifeMax");
    f_damage = patchlib_type_get_field(npc_class, "damage");
    f_defense = patchlib_type_get_field(npc_class, "defense");
    f_def_life_max = patchlib_type_get_field(npc_class, "defLifeMax");
    f_def_damage = patchlib_type_get_field(npc_class, "defDamage");
    f_def_defense = patchlib_type_get_field(npc_class, "defDefense");
    f_set_frame_size = patchlib_type_get_field(npc_class, "setFrameSize");
    f_ai_style = patchlib_type_get_field(npc_class, "aiStyle");
    patch_handle_t smoothing_id = patchlib_type_get_type("Terraria.ID", "NPCID");
    if (patchlib_is_valid(smoothing_id)) {
        patch_handle_t sets = patchlib_type_get_inner_type(smoothing_id, "Sets");
        if (patchlib_is_valid(sets)) {
            f_no_smoothing_by_type = patchlib_type_get_field(
                    sets, "NoMultiplayerSmoothingByType");
            patchlib_free(sets);
        }
        patchlib_free(smoothing_id);
    }
#if defined(__ANDROID__)
    if (patchlib_is_valid(f_type)) {
        const size_t off = il2cpp_field_get_offset(f_type);
        if (off > 0) g_npc_type_offset = (int) off;
    }
#endif
    f_active = patchlib_type_get_field(npc_class, "active");
    f_npc_boss = patchlib_type_get_field(npc_class, "boss");
#if defined(__ANDROID__)
    f_npc_hide = patchlib_type_get_field(npc_class, "hide");
    f_npc_behind_tiles = patchlib_type_get_field(npc_class, "behindTiles");
#endif

    patch_handle_t id_cls = patchlib_type_get_type("Terraria.ID", "NPCID");
    if (patchlib_is_valid(id_cls)) {
        npc_id_count = patchlib_type_get_field(id_cls, "Count");
        short c = 0;
        patchlib_field_get_value(npc_id_count, NULL, &c);
        if (c > 0) g_npc_base = c;
        patch_handle_t sets = patchlib_type_get_inner_type(id_cls, "Sets");
        if (patchlib_is_valid(sets)) {
            f_boss_head_textures =
                    patchlib_type_get_field(sets, "BossHeadTextures");
            patchlib_free(sets);
        }
        patchlib_free(id_cls);
    }

    patch_handle_t tex_cls =
            patchlib_type_get_type("Terraria.GameContent", "TextureAssets");
    if (patchlib_is_valid(tex_cls)) {
        f_texture_npc = patchlib_type_get_field(tex_cls, "Npc");
        f_npc_head_boss = patchlib_type_get_field(tex_cls, "NpcHeadBoss");
        patchlib_free(tex_cls);
    }

    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    if (patchlib_is_valid(main_cls)) {
        f_npc_frame_count = patchlib_type_get_field(main_cls, "npcFrameCount");
        f_main_players = patchlib_type_get_field(main_cls, "player");
        f_main_rand = patchlib_type_get_field(main_cls, "rand");
        f_sync_net_mode = patchlib_type_get_field(main_cls, "netMode");
#if defined(__ANDROID__)
        f_main_sprite_batch = patchlib_type_get_field(main_cls, "spriteBatch");
        /* 手机端 screenPosition 是静态属性，不是字段 */
        patch_handle_t sp_prop = patchlib_type_get_property(main_cls, "screenPosition");
        if (patchlib_is_valid(sp_prop)) {
            m_screen_pos_get = patchlib_property_get_get_method(sp_prop);
            patchlib_free(sp_prop);
        }
        f_main_npc_arr = patchlib_type_get_field(main_cls, "npc");
        m_draw_direct = patchlib_type_get_method_by_param_count(
                main_cls, "DrawNPCDirect", 4);
        patch_handle_t draw_npcs = patchlib_type_get_method_by_param_count(
                main_cls, "DrawNPCs", 1);
        if (patchlib_is_valid(draw_npcs) && patchlib_is_valid(m_draw_direct) &&
            patchlib_is_valid(f_main_sprite_batch) &&
            patchlib_is_valid(m_screen_pos_get) &&
            patchlib_is_valid(f_main_npc_arr))
            h_draw_npcs = patchlib_install_prepost_hook(draw_npcs, NULL,
                                                        draw_npcs_postfix);
        TEKLOG_DEBUG("npc: android DrawNPCs hook=%d drawDirect=%p sb=%p sp=%p arr=%p hide=%p behind=%p",
                    (int) h_draw_npcs, (void *) m_draw_direct,
                    (void *) f_main_sprite_batch, (void *) m_screen_pos_get,
                    (void *) f_main_npc_arr, (void *) f_npc_hide,
                    (void *) f_npc_behind_tiles);
#endif
        patchlib_free(main_cls);
    }

    patch_handle_t spawner_cls = patchlib_type_get_inner_type(npc_class, "Spawner");
    if (patchlib_is_valid(spawner_cls)) {
        f_spawn_day_time = patchlib_type_get_field(spawner_cls, "dayTime");
        f_spawn_surface = patchlib_type_get_field(spawner_cls, "surfaceSpawn");
        f_spawn_underground = patchlib_type_get_field(spawner_cls, "underGround");
        f_spawn_cavern = patchlib_type_get_field(spawner_cls, "deeperThanRockLayer");
        f_spawn_ocean = patchlib_type_get_field(spawner_cls, "isOcean");
        patch_handle_t spawn_an_npc = patchlib_type_get_method_by_param_count(
                spawner_cls, "SpawnAnNPC", 6);
        if (patchlib_is_valid(spawn_an_npc))
            h_spawn_an_npc = patchlib_install_prepost_hook(
                    spawn_an_npc, spawn_an_npc_prefix, NULL);
        patchlib_free(spawn_an_npc);
        patchlib_free(spawner_cls);
        TEKLOG_DEBUG("npc: natural spawn pool hook=%d", (int)h_spawn_an_npc);
    }

    patch_handle_t set_defaults = patchlib_type_get_method_by_param_count(
            npc_class, "SetDefaults", 2);
    if (patchlib_is_valid(set_defaults)) {
        h_set_defaults = patchlib_install_prepost_hook(set_defaults, NULL,
                                                       set_defaults_postfix);
        TEKLOG_DEBUG("npc: hooked NPC.SetDefaults (%d)", (int) h_set_defaults);
    } else {
        TEKLOG_ERROR("npc: NPC.SetDefaults(int,NPCSpawnParams) not found");
    }

    patch_handle_t player_cls = patchlib_type_get_type("Terraria", "Player");
    if (patchlib_is_valid(player_cls)) {
        f_player_no_aggro = patchlib_type_get_field(player_cls, "npcTypeNoAggro");
        /* Avoid detouring the very large Player.Update method: Mono crashes
         * while installing that hook on the supported desktop build. */
        patch_handle_t update = patchlib_type_get_method_by_param_count(player_cls, "Update_NPCCollision", 0);
        if (patchlib_is_valid(update))
            h_player_update = patchlib_install_prepost_hook(update, player_update_prefix, NULL);
        TEKLOG_DEBUG("npc: hooked Player.Update_NPCCollision (%d)", (int) h_player_update);
        patchlib_free(player_cls);
    }

    patch_handle_t trm_cls = patchlib_type_get_type("Terraria.GameContent",
                                                    "TownRoomManager");
    if (patchlib_is_valid(trm_cls)) {
        f_has_room = patchlib_type_get_field(trm_cls, "_hasRoom");
#if defined(__ANDROID__)
        patch_handle_t reset = patchlib_type_get_method_by_param_count(trm_cls, ".ctor", 0);
#else
        patch_handle_t world = patchlib_type_get_type("Terraria", "WorldGen");
        patch_handle_t reset = patchlib_is_valid(world)
                ? patchlib_type_get_method_by_param_count(world, "clearWorld", 0) : PATCH_NULL;
        patchlib_free(world);
#endif
        if (patchlib_is_valid(reset)) {
            h_town_room_reset = patchlib_install_prepost_hook(reset, NULL, town_room_reset_postfix);
            patchlib_free(reset);
        }
        patchlib_free(trm_cls);
    }

#if defined(__ANDROID__)
    install_npc_loot_hook();
#endif

    patch_handle_t ai = patchlib_type_get_method_by_param_count(npc_class, "AI", 0);
    if (patchlib_is_valid(ai)) {
#if defined(__ANDROID__)
        if (patchlib_install_typed_hook(ai, (void *) npc_ai_detour,
                                        (void **) &g_orig_npc_ai)) {
            TEKLOG_DEBUG("npc: fast-path typed hook installed for NPC.AI");
        } else {
            h_ai = patchlib_install_prepost_hook(ai, ai_prefix, ai_postfix);
            TEKLOG_DEBUG("npc: hooked NPC.AI via prepost (%d)", (int) h_ai);
        }
#else
        h_ai = patchlib_install_prepost_hook(ai, ai_prefix, ai_postfix);
        TEKLOG_DEBUG("npc: hooked NPC.AI (%d)", (int) h_ai);
#endif
    }

    /* 城镇 NPC 朝向/走帧兜底（见 find_frame_postfix）。
     * 必须惰性安装：FindFrame 的 IL 里（死代码）引用了
     * TownNPCProfiles.Instance，hook 安装会强制 JIT 原方法，Mono 对引用
     * 静态字段的代码会提前运行类型构造器 → TownNPCProfiles..cctor 在
     * Main.Assets 创建前执行 → LegacyNPCProfile 构造里 Main.Assets.Request
     * 空引用崩溃。等 Main.Assets 就绪（SetDefaults 后缀里探测）再装。 */

#if defined(__ANDROID__)
    {
        patch_handle_t lang_cls = patchlib_type_get_type("Terraria", "Lang");
        if (patchlib_is_valid(lang_cls)) {
            patch_handle_t get_name = patchlib_type_get_method_by_param_count(
                    lang_cls, "GetNPCName", 1);
            if (patchlib_is_valid(get_name)) {
                h_lang_get_npc_name = patchlib_install_prepost_hook(
                        get_name, lang_get_npc_name_prefix, NULL);
                patchlib_free(get_name);
                TEKLOG_DEBUG("npc: hooked Lang.GetNPCName (%d)",
                            (int)h_lang_get_npc_name);
            }
            patchlib_free(lang_cls);
        }
    }
#endif

    npc_extra_init();
    TEKLOG_DEBUG("npc: init done (base=%d, custom=%zu)",
                g_npc_base,
                tefstd_vector_size(&g_terraria_npc_registry));
}

/* 惰性安装 FindFrame 钩子（时机说明见 init 末尾注释）。
 * 由 set_defaults_postfix 触发，但第一次 SetDefaults 仍可能早于
 * Main.Assets 赋值（Main..ctor 里才创建），所以先探测 Main.Assets，
 * 未就绪就返回、等下一次 SetDefaults 再试。 */
static void find_frame_postfix(patch_handle_t this, void **args, void *result,
                               const patch_method_signature_t *sig_info) {
    find_frame_vanilla_postfix(this, args, result, sig_info);
    terraria_npc_handle_t *npc = custom_from_instance(this);
    npc_ai_callbacks *callbacks = npc ? find_ai_callbacks(npc) : NULL;
    if (!callbacks || !callbacks->frame || !patchlib_is_valid(f_frame))
        return;
    int frame[4] = {0};
    patchlib_field_get_value(f_frame, this, frame);
    callbacks->frame(npc, this, frame[3]);
}

static void ensure_find_frame_hook(void) {
    if (h_find_frame != PATCH_HOOK_INVALID_ID)
        return;
    static patch_handle_t f_main_assets = PATCH_NULL;
    static bool assets_resolved = false;
    if (!assets_resolved) {
        assets_resolved = true;
        patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
        if (patchlib_is_valid(main_cls)) {
            f_main_assets = patchlib_type_get_field(main_cls, "Assets");
            patchlib_free(main_cls);
        }
    }
    if (patchlib_is_valid(f_main_assets)) {
        patch_handle_t assets = PATCH_NULL;
        patchlib_field_get_value(f_main_assets, NULL, &assets);
        const bool ready = patchlib_is_valid(assets);
        patchlib_free(assets);
        if (!ready)
            return;   /* Main.Assets 还没创建，下次再试 */
    }
    if (g_find_frame_tried)
        return;
    g_find_frame_tried = true;
    patch_handle_t find_frame = patchlib_type_get_method_by_param_count(
            npc_class, "FindFrame", 0);
    if (patchlib_is_valid(find_frame)) {
        h_find_frame = patchlib_install_prepost_hook(find_frame, NULL,
                                                    find_frame_postfix);
        TEKLOG_DEBUG("npc: hooked NPC.FindFrame (lazy, %d)", (int) h_find_frame);
    } else {
        TEKLOG_ERROR("npc: NPC.FindFrame not found");
    }
    patchlib_free(find_frame);
}

void terraria_npc_manager_destroy(void) {
    if (h_npc_draw != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_npc_draw);
        h_npc_draw = PATCH_HOOK_INVALID_ID;
    }
    if (h_on_spawn != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_on_spawn);
        h_on_spawn = PATCH_HOOK_INVALID_ID;
    }
    npc_extra_destroy();
    npc_town_destroy();
    if (h_spawn_an_npc != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_spawn_an_npc);
        h_spawn_an_npc = PATCH_HOOK_INVALID_ID;
    }
    if (h_set_defaults != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_set_defaults);
        h_set_defaults = PATCH_HOOK_INVALID_ID;
    }
#if defined(__ANDROID__)
    if (h_lang_get_npc_name != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_lang_get_npc_name);
        h_lang_get_npc_name = PATCH_HOOK_INVALID_ID;
    }
    if (h_draw_npcs != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_draw_npcs);
        h_draw_npcs = PATCH_HOOK_INVALID_ID;
    }
#endif
    if (h_npc_loot != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_npc_loot);
        h_npc_loot = PATCH_HOOK_INVALID_ID;
    }
    if (h_town_room_reset != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_town_room_reset);
        h_town_room_reset = PATCH_HOOK_INVALID_ID;
    }
    if (h_player_update != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_player_update);
        h_player_update = PATCH_HOOK_INVALID_ID;
    }
    if (h_find_frame != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_find_frame);
        h_find_frame = PATCH_HOOK_INVALID_ID;
    }
#if defined(__ANDROID__)
    if (g_orig_npc_ai) {
        patch_handle_t ai = patchlib_type_get_method_by_param_count(npc_class, "AI", 0);
        if (patchlib_is_valid(ai)) {
            patchlib_uninstall_typed_hook(ai);
            patchlib_free(ai);
        }
        g_orig_npc_ai = NULL;
    }
#endif
    if (h_ai != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_ai);
        h_ai = PATCH_HOOK_INVALID_ID;
    }
    for (size_t i = 0; i < tefstd_vector_size(&g_terraria_npc_registry); ++i) {
        terraria_npc_handle_t **entry = tefstd_vector_at(&g_terraria_npc_registry, i);
        if (entry && *entry) {
            terraria_content_forget_sound(TERRARIA_CONTENT_NPC, *entry);
            terraria_content_forget_defaults(TERRARIA_CONTENT_NPC, *entry);
        }
    }
    npc_registry_destroy();
    tefstd_vector_destroy(&g_ai_callbacks);
    npc_difficulty_destroy();
}

void npc_manager_forget(terraria_npc_handle_t *npc) {
    terraria_content_forget_sound(TERRARIA_CONTENT_NPC, npc);
    terraria_content_forget_defaults(TERRARIA_CONTENT_NPC, npc);
    forget_ai_callbacks(npc);
    npc_town_forget(npc);
    npc_extra_forget(npc);
}

typedef struct npc_difficulty_entry {
    terraria_npc_handle_t *npc;
    bool vanilla_scaling;
    void (*difficulty_stats)(terraria_npc_handle_t *, patch_handle_t, float);
    struct npc_difficulty_entry *next;
} npc_difficulty_entry;

static npc_difficulty_entry *entries;

static npc_difficulty_entry *difficulty_entry(terraria_npc_handle_t *npc, bool create) {
    npc_difficulty_entry **link = &entries;
    while (*link && (*link)->npc != npc)
        link = &(*link)->next;
    if (!*link && create) {
        *link = calloc(1, sizeof(**link));
        if (*link)
            (*link)->npc = npc;
    }
    return *link;
}

void npc_difficulty_forget(terraria_npc_handle_t *npc) {
    npc_difficulty_entry **link = &entries;
    while (*link && (*link)->npc != npc)
        link = &(*link)->next;
    if (*link) {
        npc_difficulty_entry *entry = *link;
        *link = entry->next;
        free(entry);
    }
}

static patch_handle_t difficulty_npc_class = PATCH_NULL;
static patch_handle_t m_npc_scale_stats = PATCH_NULL;

bool terraria_npc_manager_enable_scaling(terraria_npc_handle_t *npc) {
    if (!npc)
        return false;
    if (!patchlib_is_valid(difficulty_npc_class))
        difficulty_npc_class = patchlib_type_get_type("Terraria", "NPC");
    if (!patchlib_is_valid(difficulty_npc_class))
        return false;
    if (!patchlib_is_valid(m_npc_scale_stats))
        m_npc_scale_stats = patchlib_type_get_method_by_param_count(difficulty_npc_class, "ScaleStats", 2);
    if (!patchlib_is_valid(m_npc_scale_stats))
        return false;
    npc_difficulty_entry *callbacks = difficulty_entry(npc, true);
    if (!callbacks)
        return false;
    callbacks->vanilla_scaling = true;
    return true;
}

static patch_handle_t m_world_difficulty = PATCH_NULL;
static patch_handle_t f_npc_effective_difficulty = PATCH_NULL;

bool terraria_npc_manager_set_difficulty_stats(terraria_npc_handle_t *npc,
        void (*callback)(terraria_npc_handle_t *, patch_handle_t, float)) {
    if (!npc || !callback)
        return false;
    if (!patchlib_is_valid(difficulty_npc_class))
        difficulty_npc_class = patchlib_type_get_type("Terraria", "NPC");
    if (!patchlib_is_valid(difficulty_npc_class))
        return false;
    if (!patchlib_is_valid(f_npc_effective_difficulty))
        f_npc_effective_difficulty = patchlib_type_get_field(difficulty_npc_class, "difficulty");
    if (!patchlib_is_valid(f_npc_effective_difficulty))
        return false;
    if (!patchlib_is_valid(m_world_difficulty)) {
        patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
        if (!patchlib_is_valid(main))
            return false;
        m_world_difficulty = patchlib_type_get_method_by_param_count(main, "get_Difficulty", 0);
        patchlib_free(main);
        if (!patchlib_is_valid(m_world_difficulty))
            return false;
    }
    npc_difficulty_entry *callbacks = difficulty_entry(npc, true);
    if (!callbacks)
        return false;
    callbacks->difficulty_stats = callback;
    return true;
}

void npc_difficulty_apply(terraria_npc_handle_t *npc, patch_handle_t instance,
                          const unsigned char *spawn_params) {
    /* 原版先前缩放的是默认值，此处使用已写入的自定义属性及生成参数。 */
    npc_difficulty_entry *callbacks = difficulty_entry(npc, false);
    if (callbacks && callbacks->vanilla_scaling && spawn_params) {
        /* NPCSpawnParams 依次存放三个 8 字节 Nullable 值。 */
        void *scale_args[] = {(void *)(spawn_params + 8), (void *)(spawn_params + 16)};
        patchlib_method_invoke_args(m_npc_scale_stats, instance, NULL, scale_args);
    }

    if (callbacks && callbacks->difficulty_stats) {
        float difficulty = 1.0f;
        /* difficultyOverride 位于第三个 Nullable 槽，首字节表示有值。 */
        if (spawn_params && spawn_params[16])
            memcpy(&difficulty, spawn_params + 20, sizeof(difficulty));
        else {
            union { uint64_t raw; float value; } current = {0};
            if (patchlib_method_invoke_args(m_world_difficulty, PATCH_NULL, &current, NULL))
                difficulty = current.value;
        }
        /* SyncNPC 用这个字段携带难度，客机据此选同一个属性组。 */
        patchlib_field_set_value(f_npc_effective_difficulty, instance, &difficulty);
        callbacks->difficulty_stats(npc, instance, difficulty);
    }
}

void npc_difficulty_destroy(void) {
    while (entries)
        npc_difficulty_forget(entries->npc);
    patchlib_free(m_world_difficulty);
    patchlib_free(m_npc_scale_stats);
    patchlib_free(f_npc_effective_difficulty);
    patchlib_free(difficulty_npc_class);
    m_world_difficulty = PATCH_NULL;
    m_npc_scale_stats = PATCH_NULL;
    f_npc_effective_difficulty = PATCH_NULL;
    difficulty_npc_class = PATCH_NULL;
}


/* 城镇 NPC 的入住、商店与心情。 */

enum {
    TOWN_FALLBACK_HEAD = 1, /* 向导头像。 */
    TOWN_SHOP_SLOT = 99, /* 1.4.6 原版商店使用 1–25，表容量为 100。 */
    MAX_TOWN_OFFERS = 40,
    TOWN_SPAWN_SUCCESS = 1,
    TOWN_RELOCATED_HOMELESS = 2,
    TOWN_HOUSE_NO_SPAWN = 5,
};

typedef struct {
    terraria_npc_handle_t *npc;
    terraria_npc_town_config_t config;
    size_t next_line;
    int (*shop_filter)(terraria_npc_handle_t *, size_t);
    const char *(*chat_callback)(terraria_npc_handle_t *, patch_handle_t);
    int (*shop_price)(terraria_npc_handle_t *, size_t, int);
    terraria_npc_named_offer_t *named_shop;
    size_t named_shop_count;
    bool (*named_condition)(terraria_npc_handle_t *, size_t);
    patch_handle_t (*get_head)(terraria_npc_handle_t *npc);
    int head_index;
#if defined(__ANDROID__)
    bool housing_head_added;
    patch_handle_t head_asset;
    void *head_root;
#endif
    int reported_priority;
    int reported_room_result;
    int biome_affection[8];
    patch_handle_t biome_database;
} town_entry_t;

static tefstd_vector_t town_towns, town_handles, town_hooks;
static town_entry_t *town_find_town(const terraria_npc_handle_t *npc);

static void town_free_named_shop(town_entry_t *entry) {
    for (size_t i = 0; i < entry->named_shop_count; ++i)
        free((void *)entry->named_shop[i].item_name);
    free(entry->named_shop);
    entry->named_shop = NULL;
    entry->named_shop_count = 0;
}

bool terraria_npc_manager_set_named_shop(terraria_npc_handle_t *npc,
        const terraria_npc_named_offer_t *offers, size_t count,
        bool (*condition)(terraria_npc_handle_t *, size_t)) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry || count != entry->config.shop_count || (count && !offers)) return false;
    terraria_npc_named_offer_t *copy = calloc(count, sizeof(*copy));
    if (count && !copy) return false;
    for (size_t i = 0; i < count; ++i) {
        copy[i] = offers[i];
        if (offers[i].item_name) {
            size_t size = strlen(offers[i].item_name) + 1;
            char *name = malloc(size);
            if (!name) {
                for (size_t j = 0; j < i; ++j) free((void *)copy[j].item_name);
                free(copy);
                return false;
            }
            memcpy(name, offers[i].item_name, size);
            copy[i].item_name = name;
        }
    }
    town_free_named_shop(entry);
    entry->named_shop = copy;
    entry->named_shop_count = count;
    entry->named_condition = condition;
    return true;
}
static bool town_ready, town_chat_ready, town_shop_ready, town_arrival_ready;
static short town_vanilla_items;
static patch_handle_t town_f_type, town_f_active, town_f_town, town_f_friendly, town_f_homeless;
static patch_handle_t town_f_npcs, town_f_net_mode, town_f_category;
static patch_handle_t town_f_day_time, town_f_eclipse, town_f_invasion_type;
static patch_handle_t town_f_candidates, town_f_prioritized, town_f_spawn_timer, town_m_any_npcs, town_m_spawn_town;
static patch_handle_t town_f_best_x, town_f_best_y, town_m_select_town;
static patch_handle_t town_f_room_manager, town_f_has_room, town_f_is_town_pet;
#if !defined(__ANDROID__)
static patch_handle_t town_f_npc_count;
#endif
static int town_candidate_limit;
static patch_handle_t town_f_stock, town_f_price, town_f_shop_item, town_m_defaults;
static patch_handle_t town_m_local_player, town_f_main_instance, town_m_open_shop, town_m_set_shop;
static patch_handle_t town_f_town_heads;
static patch_handle_t town_f_mood_database, town_m_biome_ctor, town_m_biome_add, town_m_personality_register;
static patch_handle_t town_m_reference_equals;
static patch_handle_t town_m_biome_types[8];
static bool town_biome_hooks_ready;
static const char *const town_biome_names[8] = {
    "ForestBiome", "SnowBiome", "DesertBiome", "JungleBiome",
    "OceanBiome", "UndergroundBiome", "HallowBiome", "MushroomBiome"
};
#if defined(__ANDROID__)
static patch_handle_t town_f_head_order;
static patch_handle_t town_f_talk, town_f_layout, town_f_icons, town_f_shop_icon, town_m_icon_texture, town_m_label, town_m_shops;
static patch_handle_t town_f_gui, town_f_pages, town_m_page_selected, town_m_open_pages, town_f_option_count;
static patch_handle_t town_m_mouse_world, town_m_inventory_open, town_f_position, town_f_width, town_f_height;
#else
static patch_handle_t town_m_talk, town_f_action_index, town_f_shops;
static patch_handle_t town_f_head_renderer, town_f_outline_textures, town_f_outline_cache;
/* PC 房屋查询 UI 的头像相关表（见 extend_housing_head_sets） */
static patch_handle_t town_f_head_id_count, town_f_cannot_draw_housing, town_f_housing_head_order;
static patch_handle_t town_f_holds_head_index;
#endif
static _Thread_local const terraria_npc_town_config_t *town_opening_shop;
static _Thread_local bool town_stocked;
static _Thread_local int town_spawn_timer_before;
static _Thread_local unsigned town_room_scan_depth;

static town_entry_t *town_find_town(const terraria_npc_handle_t *npc) {
    if (!npc)
        return NULL;
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        if (entry->npc == npc)
            return entry;
    }
    return NULL;
}

static int town_npc_type(patch_handle_t npc) {
    int type = -1;
    if (npc)
        patchlib_field_get_value(town_f_type, npc, &type);
    return type;
}

static town_entry_t *town_town_by_instance(patch_handle_t npc) {
    if (!tefstd_vector_size(&town_towns))
        return NULL;
    return town_find_town(terraria_npc_manager_get_npc(town_npc_type(npc)));
}

static patch_handle_t town_read_object(patch_handle_t town_field, patch_handle_t instance) {
    patch_handle_t value = PATCH_NULL;
    patchlib_field_get_value(town_field, instance, &value);
    return value;
}

static bool town_read_bool(patch_handle_t town_field, patch_handle_t instance) {
    bool value = false;
    patchlib_field_get_value(town_field, instance, &value);
    return value;
}

static int town_read_int(patch_handle_t town_field, patch_handle_t instance) {
    int value = 0;
    patchlib_field_get_value(town_field, instance, &value);
    return value;
}

static patch_handle_t town_array_object_at(patch_handle_t array, int index) {
    patch_handle_t npc = PATCH_NULL;
    if (array && index >= 0 && (size_t)index < patchlib_array_length(array))
        patchlib_array_at(array, (size_t)index, &npc);
    return npc;
}

static town_entry_t *town_talking_town(void) {
    if (!tefstd_vector_size(&town_towns))
        return NULL;
    patch_handle_t player = PATCH_NULL;
    if (!patchlib_method_invoke_args(town_m_local_player, PATCH_NULL, &player, NULL) || !player)
        return NULL;
    int index = -1;
#if defined(__ANDROID__)
    patchlib_field_get_value(town_f_talk, player, &index);
#else
    patchlib_method_invoke_args(town_m_talk, player, &index, NULL);
#endif
    patchlib_free(player);
    if (index < 0)
        return NULL;

    patch_handle_t array = town_read_object(town_f_npcs, PATCH_NULL);
    patch_handle_t npc = town_array_object_at(array, index);
    town_entry_t *entry = npc && town_read_bool(town_f_active, npc) ? town_town_by_instance(npc) : NULL;
    patchlib_free(npc);
    patchlib_free(array);
    return entry;
}

void npc_town_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance) {
    if (!town_find_town(npc))
        return;
    bool yes = true;
    patchlib_field_set_value(town_f_town, instance, &yes);
    patchlib_field_set_value(town_f_friendly, instance, &yes);
    /* 原版验房生成居民时只填写住宅坐标，沿用 SetDefaults 的有房状态。 */
    if (!town_room_scan_depth)
        patchlib_field_set_value(town_f_homeless, instance, &yes);
}

#if defined(__ANDROID__)
static bool town_append_housing_head(int index) {
    patch_handle_t order = town_read_object(town_f_head_order, PATCH_NULL);
    const size_t length = order ? patchlib_array_length(order) : 0;
    for (size_t i = length; i > 0; --i) {
        int existing = -1;
        patchlib_array_at(order, i - 1, &existing);
        if (existing == index) {
            patchlib_free(order);
            return true;
        }
    }
    patch_handle_t expanded = order ? patchlib_array_resize(order, length + 1, NULL) : PATCH_NULL;
    const bool added = expanded && patchlib_array_set(expanded, length, &index);
    if (added)
        patchlib_field_set_value(town_f_head_order, PATCH_NULL, &expanded);
    patchlib_free(expanded);
    patchlib_free(order);
    return added;
}
#else
/* 地图描边渲染器持有旧头像数组；扩容时保留已经生成的描边纹理。 */
static bool town_sync_town_head_renderer(patch_handle_t heads, size_t count) {
    patch_handle_t renderer = town_read_object(town_f_head_renderer, PATCH_NULL);
    if (!renderer)
        return true; /* 渲染器稍后创建时会读取新的头像数组。 */

    patch_handle_t cache = town_read_object(town_f_outline_cache, renderer);
    patch_handle_t expanded = cache ? patchlib_array_resize(cache, count, NULL) : PATCH_NULL;
    if (expanded) {
        patchlib_field_set_value(town_f_outline_textures, renderer, &heads);
        patchlib_field_set_value(town_f_outline_cache, renderer, &expanded);
    }
    const bool synced = expanded != PATCH_NULL;
    patchlib_free(expanded);
    patchlib_free(cache);
    patchlib_free(renderer);
    return synced;
}

/* PC 房屋查询 UI（Main.DrawNPCHousesInUI）：
 *   · 以 headIndexSafe <= NPCHeadID.Count 为闸门；
 *   · 再索引 CannotBeDrawnInHousingUI 与 Main._npcIndexWhoHoldsHeadIndex
 *     （长度均为 Count = 81）；
 *   · 只遍历 HeadListOrder 里列出的下标。
 * 自定义头像追加在 81 号（== Count）时闸门放行、两张表越界 → 异常被
 * Main 的 ignoreErrors 吞掉 → 整个房屋菜单不画。追加头像时把这些
 * 一起补齐（tML 对 Mod 头像同样抬高 NPCHeadID.Count）。 */
static bool town_extend_housing_head_sets(int index) {
    int need = index + 1;

    /* CannotBeDrawnInHousingUI：新槽 false（允许绘制） */
    if (patchlib_is_valid(town_f_cannot_draw_housing)) {
        patch_handle_t arr = town_read_object(town_f_cannot_draw_housing, PATCH_NULL);
        if (arr && (size_t) need > patchlib_array_length(arr)) {
            patch_handle_t bigger = patchlib_array_resize(arr, (size_t) need, NULL);
            if (bigger)
                patchlib_field_set_value(town_f_cannot_draw_housing, PATCH_NULL, &bigger);
            patchlib_free(bigger);
        }
        patchlib_free(arr);
    }

    /* HeadListOrder：把新头像下标加进绘制顺序（幂等） */
    if (patchlib_is_valid(town_f_housing_head_order)) {
        patch_handle_t order = town_read_object(town_f_housing_head_order, PATCH_NULL);
        const size_t length = order ? patchlib_array_length(order) : 0;
        bool found = false;
        for (size_t i = length; i > 0; --i) {
            int existing = -1;
            if (patchlib_array_at(order, i - 1, &existing) && existing == index) {
                found = true;
                break;
            }
        }
        if (!found) {
            patch_handle_t expanded =
                    order ? patchlib_array_resize(order, length + 1, NULL) : PATCH_NULL;
            if (expanded && patchlib_array_set(expanded, length, &index))
                patchlib_field_set_value(town_f_housing_head_order, PATCH_NULL, &expanded);
            patchlib_free(expanded);
        }
        patchlib_free(order);
    }

    /* NPCHeadID.Count 抬到 need，闸门才会放行新下标 */
    if (patchlib_is_valid(town_f_head_id_count)) {
        int count = 0;
        patchlib_field_get_value(town_f_head_id_count, PATCH_NULL, &count);
        if (count < need) {
            patchlib_field_set_value(town_f_head_id_count, PATCH_NULL, &need);
        }
    }

    /* Main._npcIndexWhoHoldsHeadIndex（实例字段）扩到 need */
    if (patchlib_is_valid(town_f_holds_head_index)) {
        patch_handle_t main_inst = town_read_object(town_f_main_instance, PATCH_NULL);
        if (main_inst) {
            patch_handle_t arr = town_read_object(town_f_holds_head_index, main_inst);
            if (arr && (size_t) need > patchlib_array_length(arr)) {
                patch_handle_t bigger = patchlib_array_resize(arr, (size_t) need, NULL);
                if (bigger)
                    patchlib_field_set_value(town_f_holds_head_index, main_inst, &bigger);
                patchlib_free(bigger);
            }
            patchlib_free(arr);
            patchlib_free(main_inst);
        }
    }
    return true;
}
#endif

/* 房屋旗帜直接把返回值用作头像下标。每种居民使用独立槽位，
 * 让按头像索引识别居民的界面能区分使用同一张占位图的 NPC。 */
static bool town_town_head_prefix(patch_handle_t instance, void **args,
                             const patch_method_signature_t *sig, void *result) {
    (void)instance;
    (void)sig;
    if (!args || !args[0] || !result || !tefstd_vector_size(&town_towns))
        return false;
    town_entry_t *entry = town_find_town(terraria_npc_manager_get_npc(*(int *)args[0]));
    if (!entry)
        return false;

    patch_handle_t heads = town_read_object(town_f_town_heads, PATCH_NULL);
    const size_t count = heads ? patchlib_array_length(heads) : 0;
    if (entry->head_index < 0 || (size_t)entry->head_index >= count) {
        entry->head_index = -1;
        patch_handle_t fallback = town_array_object_at(heads, TOWN_FALLBACK_HEAD);
        if (fallback) {
#if defined(__ANDROID__)
            // 联机切换游戏上下文时头像数组可能被替换，复用已解码的资源。
            if (!entry->head_asset && entry->get_head) {
                patch_handle_t loaded = entry->get_head(entry->npc);
                entry->head_root = patchlib_object_root(loaded);
                if (entry->head_root)
                    entry->head_asset = loaded;
            }
            patch_handle_t asset = entry->head_asset;
#else
            patch_handle_t asset = entry->get_head ? entry->get_head(entry->npc) : PATCH_NULL;
#endif
            patch_handle_t expanded = patchlib_array_resize(heads, count + 1, NULL);
            bool added = expanded && patchlib_array_set(expanded, count, asset ? &asset : &fallback);
#if defined(__ANDROID__)
            // 住房列表可能晚于头像贴图初始化，不能因此丢弃已加载的贴图。
            entry->housing_head_added = false;
#else
            added = added && town_f_head_renderer && town_f_outline_textures && town_f_outline_cache &&
                town_sync_town_head_renderer(expanded, count + 1) &&
                town_extend_housing_head_sets((int)count);
#endif
            if (added) {
                patchlib_field_set_value(town_f_town_heads, PATCH_NULL, &expanded);
                entry->head_index = (int)count;
            }
            patchlib_free(expanded);
#if !defined(__ANDROID__)
            patchlib_free(asset);
#endif
            patchlib_free(fallback);
        }
    }
#if defined(__ANDROID__)
    if (entry->head_index >= 0 && !entry->housing_head_added)
        entry->housing_head_added = town_append_housing_head(entry->head_index);
#endif
    patchlib_free(heads);
    *(int *)result = entry->head_index >= 0 ? entry->head_index : TOWN_FALLBACK_HEAD;
    return true;
}

static bool town_chat_prefix(patch_handle_t npc, void **args,
                        const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    town_entry_t *entry = town_town_by_instance(npc);
    if (!entry || !result)
        return false;
    const size_t count = entry->config.dialogue_count;
    const char *line = entry->chat_callback ? entry->chat_callback(entry->npc, npc) : NULL;
    if (!line)
        line = count ? entry->config.dialogue[entry->next_line] : "...";
    patch_handle_t text = patchlib_string_create(line);
    if (!text)
        return false;
    *(patch_handle_t *)result = text;
    if (count)
        entry->next_line = (entry->next_line + 1) % count;
    return true;
}

static void town_stock_postfix(patch_handle_t storage, void **args, void *result,
                          const patch_method_signature_t *sig) {
    (void)result;
    (void)sig;
    if (!town_opening_shop || !args || !args[0] || *(int *)args[0] != TOWN_SHOP_SLOT)
        return;

    const terraria_npc_town_config_t *config = town_opening_shop;
    patch_handle_t array = town_read_object(town_f_stock, storage);
    const size_t length = array ? patchlib_array_length(array) : 0;
    town_stocked = length >= config->shop_count;
    for (size_t i = 0; i < length; ++i) {
        patch_handle_t item = PATCH_NULL;
        patchlib_array_at(array, i, &item);
        if (!item) {
            town_stocked = false;
            continue;
        }
        const bool offer = i < config->shop_count;
        int id = offer ? config->shop[i].item_id : 0;
        patch_handle_t variant = PATCH_NULL;
        void *defaults_args[] = {&id, &variant};
        if (patchlib_method_invoke_args(town_m_defaults, item, NULL, defaults_args)) {
            /* Nullable<int> 的 HasValue 和对齐后的铜币值。 */
            struct { uint8_t present; int32_t value; } price = {
                offer, offer ? config->shop[i].copper : 0
            };
            bool is_shop_item = offer;
#if defined(__ANDROID__)
            /* 按 IL2CPP 的 Nullable<int> 布局写入价格。 */
            void *slot = patchlib_field_get_pointer(town_f_price, item);
            if (slot)
                memcpy(slot, &price, sizeof(price));
            else
                town_stocked = false;
#else
            patchlib_field_set_value(town_f_price, item, &price);
#endif
            patchlib_field_set_value(town_f_shop_item, item, &is_shop_item);
        } else {
            town_stocked = false;
        }
        patchlib_free(item);
    }
    patchlib_free(array);
}

static bool town_open_custom_shop(const town_entry_t *entry) {
    if (!entry || !entry->config.shop_count || town_opening_shop)
        return false;
    patch_handle_t main = town_read_object(town_f_main_instance, PATCH_NULL);
    if (!main)
        return false;
    patch_handle_t shops = PATCH_NULL;
#if defined(__ANDROID__)
    patchlib_method_invoke_args(town_m_shops, main, &shops, NULL);
#else
    shops = town_read_object(town_f_shops, main);
#endif
    patch_handle_t storage = town_array_object_at(shops, TOWN_SHOP_SLOT);
    patchlib_free(shops);
    if (!storage) {
        patchlib_free(main);
        TEKLOG_ERROR("城镇 NPC 专用商店槽 %d 不可用", TOWN_SHOP_SLOT);
        return false;
    }
    patchlib_free(storage);

    int index = TOWN_SHOP_SLOT;
    void *args[] = {&index};
    terraria_npc_town_config_t config = entry->config;
    terraria_npc_shop_offer_t offers[MAX_TOWN_OFFERS];
    /* 每次开店重新筛选商品，保留原来的货架顺序。 */
    if (entry->shop_filter || entry->shop_price || entry->named_shop) {
        config.shop_count = 0;
        for (size_t i = 0; i < entry->config.shop_count; ++i) {
            int id = entry->shop_filter ? entry->shop_filter(entry->npc, i)
                                        : entry->config.shop[i].item_id;
            if (entry->named_shop) {
                const terraria_npc_named_offer_t *offer = &entry->named_shop[i];
                id = offer->item_name ? terraria_content_resolve(TERRARIA_CONTENT_ITEM, offer->item_name)
                                      : offer->item_id;
                static const char *const fields[] = {"moonPhase", "hardMode", "dayTime", "bloodMoon"};
                int expected[] = {offer->moon_phase, offer->hardmode, offer->daytime, offer->blood_moon};
                patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
                for (int j = 0; j < 4 && id > 0; ++j) {
                    if (expected[j] < 0) continue;
                    patch_handle_t field = patchlib_type_get_field(main, fields[j]);
                    int value = 0;
                    if (patchlib_is_valid(field)) patchlib_field_get_value(field, PATCH_NULL, &value);
                    else value = -1;
                    patchlib_free(field);
                    if (j && value != 0) value = 1;
                    if (value != expected[j]) id = 0;
                }
                patchlib_free(main);
                if (id > 0 && entry->named_condition && !entry->named_condition(entry->npc, i)) id = 0;
            }
            if (id <= 0 || id >= terraria_item_manager_get_count())
                continue;
            const int price = entry->shop_price
                    ? entry->shop_price(entry->npc, i, entry->config.shop[i].copper)
                    : entry->config.shop[i].copper;
            if (price <= 0 || price > 100000000)
                continue;
            offers[config.shop_count] = entry->config.shop[i];
            offers[config.shop_count].item_id = id;
            offers[config.shop_count++].copper = price;
        }
        config.shop = offers;
    }
    town_opening_shop = &config;
    town_stocked = false;
    const bool invoked = patchlib_method_invoke_args(town_m_open_shop, main, NULL, args);
    town_opening_shop = NULL;
    patchlib_free(main);
    if (!invoked || !town_stocked) {
        int closed = 0;
        void *close_args[] = {&closed};
        patchlib_method_invoke_args(town_m_set_shop, PATCH_NULL, NULL, close_args);
        TEKLOG_ERROR("城镇 NPC 商店库存初始化失败");
        return false;
    }
    return true;
}

/* 邻居表：原版 ProcessMood 用 bool[NPCID.Count] 收集附近居民，
 * 自定义居民（type >= NPCID.Count）在里面必然越界 → 任何原版居民附近
 * 有自定义居民时，SetTalkNPC 的 GetShoppingSettings 抛异常、对话打不开。
 * 双端都在 GetNearbyResidentNPCs 返回后移除超出类型域的条目。 */
static void town_nearby_mood_postfix(patch_handle_t helper, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void)helper;
    (void)args;
    (void)sig;
    if (!result || !tefstd_vector_size(&town_towns))
        return;
    patch_handle_t list = *(patch_handle_t *)result;
    if (!list)
        return;
    patch_handle_t array = patchlib_list_get_array(list);
    patch_handle_t count_field = patchlib_type_get_field(il2cpp_object_get_class(list), "_size");
    if (!array || !count_field)
        return;
    int length = town_read_int(count_field, list);
    const int vanilla_count = terraria_npc_id_get_count();
    for (int i = length; i-- > 0;) {
        patch_handle_t npc = town_array_object_at(array, i);
        /* 保留原版按距离计算的人数，只防止原版按类型索引时越界。 */
        if (npc && town_npc_type(npc) >= vanilla_count)
            patchlib_list_remove_at(list, (size_t)i);
    }
}

#if defined(__ANDROID__)
static void town_shop_button_postfix(patch_handle_t dialogue, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void)result;
    (void)sig;
    if (!town_shop_ready || !args || !args[0] || !args[1])
        return;
    /* ffi 的参数槽保存 ref 指针，实际输出在调用方栈上。 */
    patch_handle_t *text_out = *(patch_handle_t **)args[0];
    patch_handle_t *texture_out = *(patch_handle_t **)args[1];
    if (!text_out || !texture_out)
        return;
    const town_entry_t *entry = town_talking_town();
    if (!entry || !entry->config.shop_count)
        return;

    patch_handle_t layout = town_read_object(town_f_layout, PATCH_NULL);
    patch_handle_t icons = layout ? town_read_object(town_f_icons, layout) : PATCH_NULL;
    patch_handle_t icon = icons ? town_read_object(town_f_shop_icon, icons) : PATCH_NULL;
    patch_handle_t texture = PATCH_NULL;
    if (!icon || !patchlib_method_invoke_args(town_m_icon_texture, icon, &texture, NULL) || !texture)
        return;
    patch_handle_t key = patchlib_string_create("LegacyInterface.28");
    patch_handle_t text = PATCH_NULL;
    void *label_args[] = {&key};
    if (key)
        patchlib_method_invoke_args(town_m_label, PATCH_NULL, &text, label_args);
    if (!text)
        text = patchlib_string_create("Shop");
    if (text) {
        *text_out = text;
        *texture_out = texture;
        if (dialogue && town_read_int(town_f_option_count, dialogue) == 0) {
            int count = 1;
            patchlib_field_set_value(town_f_option_count, dialogue, &count);
        }
    }
}

static bool town_shop_click_prefix(patch_handle_t dialogue, void **args,
                              const patch_method_signature_t *sig, void *result) {
    (void)dialogue;
    (void)args;
    (void)sig;
    (void)result;
    if (!town_shop_ready)
        return false;
    const town_entry_t *entry = town_talking_town();
    if (!entry || !entry->config.shop_count)
        return false;
    patch_handle_t gui = town_read_object(town_f_gui, PATCH_NULL);
    patch_handle_t pages = gui ? town_read_object(town_f_pages, gui) : PATCH_NULL;
    if (pages && town_open_custom_shop(entry)) {
        /* 页面选择由移动端 GUI 管理，控制器和触控走同一入口。 */
        int inventory = 2, shop = 4; /* GUIPageIcons.Category */
        uint64_t selected = 0;
        void *selected_args[] = {&shop};
        if (!patchlib_method_invoke_args(town_m_page_selected, pages, &selected, selected_args) ||
            !selected) {
            void *open_args[] = {&inventory, &shop};
            if (!patchlib_method_invoke_args(town_m_open_pages, pages, NULL, open_args))
                TEKLOG_ERROR("城镇 NPC 商店页面打开失败");
        }
    }
    return true;
}

static void town_target_postfix(patch_handle_t self, void **args, void *result,
                           const patch_method_signature_t *sig) {
    (void)self;
    (void)sig;
    if (!result || *(patch_handle_t *)result || !tefstd_vector_size(&town_towns))
        return;

    typedef struct { float x, y; } position_t;
    position_t aim = {0}, player_pos = {0};
    uint64_t inventory = 0;
    patch_handle_t player = PATCH_NULL;
    if (!patchlib_method_invoke_args(town_m_inventory_open, PATCH_NULL, &inventory, NULL) ||
        inventory || !patchlib_method_invoke_args(town_m_mouse_world, PATCH_NULL, &aim, NULL) ||
        !patchlib_method_invoke_args(town_m_local_player, PATCH_NULL, &player, NULL) || !player)
        return;
    patchlib_field_get_value(town_f_position, player, &player_pos);
    if (fabsf(aim.x - player_pos.x) > 96 || fabsf(aim.y - player_pos.y) > 80)
        return;
    patch_handle_t array = town_read_object(town_f_npcs, PATCH_NULL);
    const size_t size = array ? patchlib_array_length(array) : 0;
    for (size_t i = 0; i < size; ++i) {
        patch_handle_t npc = town_array_object_at(array, (int)i);
        if (!npc || !town_read_bool(town_f_active, npc) || !town_town_by_instance(npc))
            continue;
        position_t pos = {0};
        patchlib_field_get_value(town_f_position, npc, &pos);
        if (aim.x >= pos.x && aim.x < pos.x + town_read_int(town_f_width, npc) &&
            aim.y >= pos.y && aim.y < pos.y + town_read_int(town_f_height, npc)) {
            *(patch_handle_t *)result = npc;
            if (args && args[0] && *(bool **)args[0])
                **(bool **)args[0] = false;
            return;
        }
    }
}
#else
static bool town_shop_condition_prefix(patch_handle_t action, void **args,
                                   const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    if (!town_shop_ready || !result || town_read_int(town_f_action_index, action) != TOWN_SHOP_SLOT)
        return false;
    const town_entry_t *entry = town_talking_town();
    *(bool *)result = entry && entry->config.shop_count;
    return true;
}

static bool town_shop_interact_prefix(patch_handle_t action, void **args,
                                  const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    if (town_read_int(town_f_action_index, action) != TOWN_SHOP_SLOT)
        return false;
    town_open_custom_shop(town_talking_town());
    return true;
}

static patch_handle_t town_m_register_shop;
static bool town_desktop_shop_registered;

static void town_register_desktop_shop(patch_handle_t self, void **args, void *result,
                                  const patch_method_signature_t *sig) {
    (void)self;
    (void)args;
    (void)result;
    (void)sig;
    if (!town_shop_ready || town_desktop_shop_registered)
        return;
    int unused_npc = -1, index = TOWN_SHOP_SLOT;
    patch_handle_t custom_key = PATCH_NULL;
    void *parameters[] = {&unused_npc, &index, &custom_key};
    town_desktop_shop_registered = patchlib_method_invoke_args(
        town_m_register_shop, PATCH_NULL, NULL, parameters);
}
#endif

/* ScoreRoom 的兼容性查询依赖原版样本；普通自定义居民使用类别 0。 */
static bool town_room_compatibility_prefix(patch_handle_t manager, void **args,
                                      const patch_method_signature_t *sig, void *result) {
    (void)manager;
    (void)sig;
    if (!args || !args[0] || !args[1] || !result ||
        !town_find_town(terraria_npc_manager_get_npc(*(int *)args[0])))
        return false;
    patch_handle_t resident = *(patch_handle_t *)args[1];
    if (!resident)
        return false;
    *(bool *)result = town_read_int(town_f_category, resident) != 0;
    return true;
}

/* 只在原版计时器完成一轮重算后补录候选，与 tModLoader 的注入点一致。 */
static bool town_candidate_update_prefix(patch_handle_t main, void **args,
                                    const patch_method_signature_t *sig, void *result) {
    (void)main;
    (void)args;
    (void)sig;
    (void)result;
    town_spawn_timer_before = town_read_int(town_f_spawn_timer, PATCH_NULL);
    return false;
}

static void town_candidate_update_postfix(patch_handle_t main, void **args, void *result,
                                     const patch_method_signature_t *sig) {
    (void)main;
    (void)args;
    (void)result;
    (void)sig;
    if (!town_candidate_limit || town_spawn_timer_before <= 0 ||
        town_read_int(town_f_spawn_timer, PATCH_NULL) != 0 || town_read_int(town_f_net_mode, PATCH_NULL) != 0)
        return;

    if (!terraria_npc_manager_ensure_town_rooms(town_candidate_limit))
        return;

    patch_handle_t candidates = town_read_object(town_f_candidates, PATCH_NULL);
    if (!candidates)
        return;
    const size_t length = patchlib_array_length(candidates);
    /* 城镇 NPC 候选表是 bool[]，每项按一字节读写。 */
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        int id = entry->npc->runtime_id;
        if (id < terraria_npc_id_get_count() || id >= town_candidate_limit || (size_t)id >= length)
            continue;

        bool allowed = false;
        if (entry->config.can_move_in) {
            uint64_t exists = 1;
            void *any_args[] = {&id};
            allowed = patchlib_method_invoke_args(town_m_any_npcs, PATCH_NULL, &exists, any_args) &&
                      !exists && entry->config.can_move_in(entry->npc);
        }
        if (!patchlib_array_set(candidates, (size_t)id, &allowed)) {
            if (allowed)
                TEKLOG_DEBUG("城镇 NPC：无法写入候选 %d", id);
            continue;
        }
        if (!allowed) {
            entry->reported_priority = -1;
            continue;
        }
        if (town_read_int(town_f_prioritized, PATCH_NULL) == 0)
            patchlib_field_set_value(town_f_prioritized, PATCH_NULL, &id);
        const int priority = town_read_int(town_f_prioritized, PATCH_NULL);
        if (priority != entry->reported_priority) {
            TEKLOG_DEBUG("城镇 NPC：候选 %d 已登记，原版当前优先候选 %d", id, priority);
            entry->reported_priority = priority;
        }
    }
    patchlib_free(candidates);
}

static bool town_candidate_room_scan_prefix(patch_handle_t world, void **args,
                                            const patch_method_signature_t *sig, void *result) {
    (void)world;
    (void)args;
    (void)sig;
    (void)result;
    ++town_room_scan_depth;
    return false;
}

/* 周期验房找到空房后，用原版允许新居民的入口重试。
 * 优先值可能已被原版的无家居民扫描改写，或因上一次迁入清成 0。 */
static void town_candidate_room_scan_postfix(patch_handle_t world, void **args, void *result,
                                        const patch_method_signature_t *sig) {
    (void)world;
    (void)sig;
    --town_room_scan_depth;
    if (!town_candidate_limit || !result || *(int *)result != TOWN_HOUSE_NO_SPAWN ||
        !args || !args[0] || !args[1] || !args[2] || *(bool *)args[2] ||
        town_read_int(town_f_net_mode, PATCH_NULL) != 0 ||
        !town_read_bool(town_f_day_time, PATCH_NULL) || town_read_bool(town_f_eclipse, PATCH_NULL) ||
        town_read_int(town_f_invasion_type, PATCH_NULL) > 0)
        return;

    const int priority = town_read_int(town_f_prioritized, PATCH_NULL);
    patch_handle_t candidates = town_read_object(town_f_candidates, PATCH_NULL);
    if (!candidates)
        return;

    const size_t length = patchlib_array_length(candidates);
    town_entry_t *selected = NULL;
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        const int id = entry->npc->runtime_id;
        if (!entry->config.can_move_in || id < terraria_npc_id_get_count() ||
            id >= town_candidate_limit || (size_t)id >= length ||
            (selected && id != priority))
            continue;
        bool allowed = false;
        if (patchlib_array_at(candidates, (size_t)id, &allowed) && allowed) {
            selected = entry;
            if (id == priority)
                break;
        }
    }
    patchlib_free(candidates);
    if (!selected)
        return;

    int id = selected->npc->runtime_id;
    if (id != priority) {
        /* 先检查原版能否给这间房选出候选，保留可入住的原版居民优先级。 */
        int x = town_read_int(town_f_best_x, PATCH_NULL);
        int y = town_read_int(town_f_best_y, PATCH_NULL);
        void *select_args[] = {&x, &y};
        uint64_t native_id = 0;
        if (!patchlib_method_invoke_args(town_m_select_town, PATCH_NULL, &native_id, select_args) ||
            ((int)native_id > 0 && (int)native_id < terraria_npc_id_get_count()))
            return;

        patchlib_field_set_value(town_f_prioritized, PATCH_NULL, &id);
    }

    bool can_spawn = true;
    void *spawn_args[] = {args[0], args[1], &can_spawn};
    uint64_t outcome = TOWN_HOUSE_NO_SPAWN;
    const bool invoked = patchlib_method_invoke_args(town_m_spawn_town, PATCH_NULL, &outcome, spawn_args);
    if ((!invoked || ((int)outcome != TOWN_SPAWN_SUCCESS &&
                     (int)outcome != TOWN_RELOCATED_HOMELESS)) && id != priority &&
        town_read_int(town_f_prioritized, PATCH_NULL) == id) {
        int saved_priority = priority;
        patchlib_field_set_value(town_f_prioritized, PATCH_NULL, &saved_priority);
    }
    if (invoked) {
        *(int *)result = (int)outcome;
        if (selected->reported_room_result != (int)outcome || (int)outcome == TOWN_SPAWN_SUCCESS) {
            TEKLOG_DEBUG("城镇 NPC：候选 %d 的原版验房重试结果 %d（原优先候选 %d）",
                        id, (int)outcome, priority);
            selected->reported_room_result = (int)outcome;
        }
    }
}

static bool town_array_covers(patch_handle_t town_field, patch_handle_t instance, int total) {
    patch_handle_t array = town_read_object(town_field, instance);
    const bool covers = array && patchlib_array_length(array) >= (size_t)total;
    patchlib_free(array);
    return covers;
}

void npc_town_resize_candidates(int vanilla_count, int total) {
    if (!town_arrival_ready || total <= vanilla_count)
        return;
    bool has_arrivals = false;
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        const town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        if (entry->config.can_move_in) {
            has_arrivals = true;
            break;
        }
    }
    if (!has_arrivals)
        return;
    patch_handle_t manager = town_read_object(town_f_room_manager, PATCH_NULL);
    const bool tables_ready = manager && town_array_covers(town_f_has_room, manager, total) &&
        town_array_covers(town_f_candidates, PATCH_NULL, total) && town_array_covers(town_f_is_town_pet, PATCH_NULL, total);
    patchlib_free(manager);
    if (!tables_ready) {
        TEKLOG_DEBUG("城镇 NPC：原版候选或房屋表尚未扩到 %d", total);
        town_candidate_limit = 0;
        return;
    }

#if defined(__ANDROID__)
    if (!terraria_town_pe_patch_candidates(vanilla_count, total)) {
        town_candidate_limit = 0;
        return;
    }
#else
    short count = 0;
    patchlib_field_get_value(town_f_npc_count, PATCH_NULL, &count);
    if (count != total) {
        TEKLOG_DEBUG("城镇 NPC：原版候选上限为 %d，预期 %d", count, total);
        town_candidate_limit = 0;
        return;
    }
#endif
    town_candidate_limit = total;
}

/* 原版攻击入口（AI_007）按 NPCID.Sets 四张表决定城镇 NPC 是否主动
 * 攻击：AttackType==3（近战）、AttackAverageChance>0（触发密度）、
 * AttackTime（挥击时长）、AttackFrameCount（攻击帧数）。自定义 type
 * 的槽位默认空值（不攻击），配置了 town.attack 的居民在扩容后写入。 */

bool npc_town_attack_stats(terraria_npc_handle_t *npc,
                            terraria_npc_town_attack_t *out) {
    if (!npc || !out)
        return false;
    town_entry_t *entry = town_find_town(npc);
    if (!entry || !entry->config.has_attack || entry->config.attack.damage <= 0)
        return false;
    *out = entry->config.attack;
    return true;
}

static patch_handle_t town_keep(patch_handle_t handle) {
    if (!handle || tefstd_vector_push_back(&town_handles, &handle))
        return handle;
    patchlib_free(handle);
    return PATCH_NULL;
}

static patch_handle_t town_field(patch_handle_t cls, const char *name) {
    return cls ? town_keep(patchlib_type_get_field(cls, name)) : PATCH_NULL;
}

static patch_handle_t town_method(patch_handle_t cls, const char *name, int count) {
    return cls ? town_keep(patchlib_type_get_method_by_param_count(cls, name, count)) : PATCH_NULL;
}

static bool town_hook(patch_handle_t target, prefix_callback_t pre, postfix_callback_t post) {
    if (!target)
        return false;
    patch_hook_id_t id = patchlib_install_prepost_hook(target, pre, post);
    if (id == PATCH_HOOK_INVALID_ID)
        return false;
    if (tefstd_vector_push_back(&town_hooks, &id))
        return true;
    patchlib_uninstall_hook(id);
    return false;
}

/* 原版有两个 Register 重载，按首参数类型选择接收 NPC ID 的版本。 */
static patch_handle_t town_personality_register_method(patch_handle_t cls) {
    tefstd_vector_t methods;
    tefstd_vector_init(&methods, sizeof(patch_handle_t));
    if (!patchlib_type_get_methods(cls, true, &methods))
        return PATCH_NULL;
    patch_handle_t found = PATCH_NULL;
    for (size_t i = 0; i < methods.size; ++i) {
        patch_handle_t m = *(patch_handle_t *)tefstd_vector_at(&methods, i);
        if (!found && patchlib_method_get_name(m) &&
            strcmp(patchlib_method_get_name(m), "Register") == 0 &&
            patchlib_method_get_param_count(m) == 2) {
            patch_method_signature_t sig;
            if (patchlib_method_get_signature(m, &sig)) {
                patch_handle_t type = sig.arg_type_handles.size
                        ? *(patch_handle_t *)tefstd_vector_at(&sig.arg_type_handles, 0)
                        : PATCH_NULL;
                const char *name = type ? patchlib_type_get_name(type) : NULL;
                if (name && strcmp(name, "Int32") == 0)
                    found = m;
                patchlib_method_signature_free(&sig);
            }
        }
        if (m != found)
            patchlib_free(m);
    }
    tefstd_vector_destroy(&methods);
    return town_keep(found);
}

static bool town_mood_prefix(patch_handle_t helper, void **args,
                        const patch_method_signature_t *sig, void *result) {
    (void)sig;
    (void)result;
    if (!args || !args[1])
        return false;
    town_entry_t *entry = town_town_by_instance(*(patch_handle_t *)args[1]);
    if (!entry)
        return false;

    bool configured = false;
    for (size_t i = 0; i < 8; ++i)
        configured = configured || entry->biome_affection[i] != 0;
    if (!configured)
        return false;

    /* 构造完偏好列表后一次性注册，失败时不改写原版数据库。 */
    patch_handle_t database = town_read_object(town_f_mood_database, helper);
    if (entry->biome_database && database) {
        uint64_t same = 0;
        void *compare[] = {&database, &entry->biome_database};
        if (patchlib_method_invoke_args(town_m_reference_equals, PATCH_NULL, &same, compare) && same) {
            patchlib_free(database);
            return false;
        }
    }
    patch_handle_t trait = PATCH_NULL;
    bool ok = database && patchlib_constructor_invoke(town_m_biome_ctor, &trait, NULL) && trait;
    for (size_t i = 0; ok && i < 8; ++i) {
        if (!entry->biome_affection[i])
            continue;
        patch_handle_t biome = PATCH_NULL;
        ok = patchlib_constructor_invoke(town_m_biome_types[i], &biome, NULL) && biome;
        if (ok) {
            int level = entry->biome_affection[i];
            void *params[] = {&level, &biome};
            ok = patchlib_method_invoke_args(town_m_biome_add, trait, NULL, params);
        }
        patchlib_free(biome);
    }
    if (ok) {
        int id = entry->npc->runtime_id;
        void *params[] = {&id, &trait};
        ok = patchlib_method_invoke_args(town_m_personality_register, database, NULL, params);
    }
    if (!ok) {
        TEKLOG_ERROR("npc: cannot register biome preferences");
    } else {
        patchlib_free(entry->biome_database);
        entry->biome_database = database;
        database = PATCH_NULL;
    }
    patchlib_free(trait);
    patchlib_free(database);
    return false;
}

static bool town_install_biome_hooks(void) {
    if (town_biome_hooks_ready)
        return true;
    patch_handle_t mood = town_keep(patchlib_type_get_type("Terraria.GameContent", "ShopHelper"));
    patch_handle_t db = town_keep(patchlib_type_get_type("Terraria.GameContent.Personalities", "PersonalityDatabase"));
    patch_handle_t list = town_keep(patchlib_type_get_type("Terraria.GameContent.Personalities", "BiomePreferenceListTrait"));
    patch_handle_t object = town_keep(patchlib_type_get_type("System", "Object"));
    town_f_mood_database = town_field(mood, "_database");
    town_m_biome_ctor = town_method(list, ".ctor", 0);
    town_m_biome_add = town_method(list, "Add", 2);
    town_m_personality_register = db ? town_personality_register_method(db) : PATCH_NULL;
    town_m_reference_equals = town_method(object, "ReferenceEquals", 2);
    bool ok = town_f_mood_database && town_m_biome_ctor && town_m_biome_add && town_m_personality_register && town_m_reference_equals;
    for (size_t i = 0; i < 8; ++i) {
        patch_handle_t type = town_keep(patchlib_type_get_type("Terraria.GameContent.Personalities", town_biome_names[i]));
        town_m_biome_types[i] = town_method(type, ".ctor", 0);
        ok = ok && town_m_biome_types[i];
    }
    town_biome_hooks_ready = ok && town_hook(town_method(mood, "ProcessMood", 2), town_mood_prefix, NULL);
    return town_biome_hooks_ready;
}

void npc_town_sync_attack_sets(int total) {
    static patch_handle_t f_attack_type = PATCH_NULL;
    static patch_handle_t f_attack_chance = PATCH_NULL;
    static patch_handle_t f_attack_time = PATCH_NULL;
    static patch_handle_t f_attack_frames = PATCH_NULL;
    static patch_handle_t f_danger_range = PATCH_NULL;
    static bool resolved = false;

    bool has_attack = false;
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        const town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        if (entry->config.has_attack) {
            has_attack = true;
            break;
        }
    }
    if (!has_attack)
        return;

    if (!resolved) {
        resolved = true;
        patch_handle_t ids = patchlib_type_get_type("Terraria.ID", "NPCID");
        if (patchlib_is_valid(ids)) {
            patch_handle_t sets = patchlib_type_get_inner_type(ids, "Sets");
            if (patchlib_is_valid(sets)) {
                f_attack_type = town_keep(patchlib_type_get_field(sets, "AttackType"));
                f_attack_chance = town_keep(patchlib_type_get_field(sets, "AttackAverageChance"));
                f_attack_time = town_keep(patchlib_type_get_field(sets, "AttackTime"));
                f_attack_frames = town_keep(patchlib_type_get_field(sets, "AttackFrameCount"));
                f_danger_range = town_keep(patchlib_type_get_field(sets, "DangerDetectRange"));
            }
            patchlib_free(ids);
        }
    }
    if (!patchlib_is_valid(f_attack_type) || !patchlib_is_valid(f_attack_chance) ||
        !patchlib_is_valid(f_attack_time) || !patchlib_is_valid(f_attack_frames))
        return;

    int written = 0;
    patch_handle_t arr_type = town_read_object(f_attack_type, PATCH_NULL);
    patch_handle_t arr_chance = town_read_object(f_attack_chance, PATCH_NULL);
    patch_handle_t arr_time = town_read_object(f_attack_time, PATCH_NULL);
    patch_handle_t arr_frames = town_read_object(f_attack_frames, PATCH_NULL);
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        if (!entry->config.has_attack)
            continue;
        const terraria_npc_town_attack_t *atk = &entry->config.attack;
        const int id = entry->npc->runtime_id;
        if (id < 0 || id >= total || atk->damage <= 0 || atk->average_chance <= 0 ||
            atk->attack_time <= 0 || atk->frame_count < 0) {
            TEKLOG_DEBUG("城镇 NPC %d 攻击配置非法（damage=%d chance=%d "
                        "time=%d frames=%d total=%d），跳过", id,
                        atk->damage, atk->average_chance, atk->attack_time,
                        atk->frame_count, total);
            continue;
        }
        int attack_type = 3;   /* 近战挥击 */
        int chance = atk->average_chance;
        int time = atk->attack_time;
        int frames = atk->frame_count;
        int danger_range = atk->danger_range > 0 ? atk->danger_range : 200;
        if (patchlib_is_valid(arr_type))
            patchlib_array_set(arr_type, (size_t) id, &attack_type);
        if (patchlib_is_valid(arr_chance))
            patchlib_array_set(arr_chance, (size_t) id, &chance);
        if (patchlib_is_valid(arr_time))
            patchlib_array_set(arr_time, (size_t) id, &time);
        if (patchlib_is_valid(arr_frames))
            patchlib_array_set(arr_frames, (size_t) id, &frames);
        if (patchlib_is_valid(f_danger_range)) {
            patch_handle_t arr_range = town_read_object(f_danger_range, PATCH_NULL);
            if (arr_range && (size_t) id < patchlib_array_length(arr_range))
                patchlib_array_set(arr_range, (size_t) id, &danger_range);
            patchlib_free(arr_range);
        }
        written++;
    }
    if (patchlib_is_valid(arr_type)) patchlib_free(arr_type);
    if (patchlib_is_valid(arr_chance)) patchlib_free(arr_chance);
    if (patchlib_is_valid(arr_time)) patchlib_free(arr_time);
    if (patchlib_is_valid(arr_frames)) patchlib_free(arr_frames);
    if (written)
        TEKLOG_DEBUG("城镇 NPC：已写入 %d 条攻击 Sets（total=%d）", written, total);
}



static void town_install_town_hooks(void) {
    patch_handle_t npc = town_keep(patchlib_type_get_type("Terraria", "NPC"));
    patch_handle_t main = town_keep(patchlib_type_get_type("Terraria", "Main"));
    patch_handle_t player = town_keep(patchlib_type_get_type("Terraria", "Player"));
    patch_handle_t world = town_keep(patchlib_type_get_type("Terraria", "WorldGen"));
    patch_handle_t rooms = town_keep(patchlib_type_get_type("Terraria.GameContent", "TownRoomManager"));
    patch_handle_t item = town_keep(patchlib_type_get_type("Terraria", "Item"));
    patch_handle_t ids = town_keep(patchlib_type_get_type("Terraria.ID", "ItemID"));
    patch_handle_t count = town_field(ids, "Count");
    if (count)
        patchlib_field_get_value(count, PATCH_NULL, &town_vanilla_items);

    town_f_type = town_field(npc, "type");
    town_f_active = town_field(npc, "active");
    town_f_town = town_field(npc, "townNPC");
    town_f_friendly = town_field(npc, "friendly");
    town_f_homeless = town_field(npc, "homeless");
    if (!town_f_type || !town_f_active || !town_f_town || !town_f_friendly || !town_f_homeless)
        return;
    patch_handle_t textures = town_keep(patchlib_type_get_type("Terraria.GameContent", "TextureAssets"));
    town_f_town_heads = town_field(textures, "NpcHead");
#if !defined(__ANDROID__)
    patch_handle_t renderer = town_keep(patchlib_type_get_type("Terraria.Graphics.Renderers", "OutlinedTextureRenderer"));
    town_f_head_renderer = town_field(main, "TownNPCHeadRenderer");
    town_f_outline_textures = town_field(renderer, "_matchingArray");
    town_f_outline_cache = town_field(renderer, "_contents");
    /* PC 房屋查询 UI 的头像相关表（见 extend_housing_head_sets） */
    patch_handle_t head_ids = town_keep(patchlib_type_get_type("Terraria.ID", "NPCHeadID"));
    town_f_head_id_count = town_field(head_ids, "Count");
    patch_handle_t head_sets = head_ids
            ? town_keep(patchlib_type_get_inner_type(head_ids, "Sets")) : PATCH_NULL;
    town_f_cannot_draw_housing = town_field(head_sets, "CannotBeDrawnInHousingUI");
    town_f_housing_head_order = town_field(head_sets, "HeadListOrder");
    town_f_holds_head_index = town_field(main, "_npcIndexWhoHoldsHeadIndex");
#endif
    patch_handle_t mood = town_keep(patchlib_type_get_type("Terraria.GameContent", "ShopHelper"));
    /* 邻居表过滤（见 nearby_mood_postfix）：不过滤会让 ProcessMood 越界，
     * 自定义居民住在附近时，任何原版居民的对话/商店直接打不开。双端必装。 */
    const bool nearby_ok =
            town_hook(town_method(mood, "GetNearbyResidentNPCs", 3), NULL, town_nearby_mood_postfix);
    town_chat_ready = town_f_town_heads && nearby_ok &&
        town_hook(town_method(npc, "TypeToDefaultHeadIndex", 1), town_town_head_prefix, NULL) &&
        town_hook(town_method(npc, "GetChat", 0), town_chat_prefix, NULL);
    town_f_npcs = town_field(main, "npc");
    town_f_net_mode = town_field(main, "netMode");
    town_f_category = town_field(npc, "housingCategory");
    town_f_spawn_timer = town_field(main, "checkForSpawns");
    town_f_day_time = town_field(main, "dayTime");
    town_f_eclipse = town_field(main, "eclipse");
    town_f_invasion_type = town_field(main, "invasionType");
    town_f_candidates = town_field(main, "townNPCCanSpawn");
    town_f_prioritized = town_field(world, "prioritizedTownNPCType");
    town_f_room_manager = town_field(world, "TownManager");
    town_f_has_room = town_field(rooms, "_hasRoom");
    patch_handle_t npc_ids = town_keep(patchlib_type_get_type("Terraria.ID", "NPCID"));
    patch_handle_t sets = npc_ids ? town_keep(patchlib_type_get_inner_type(npc_ids, "Sets")) : PATCH_NULL;
    town_f_is_town_pet = town_field(sets, "IsTownPet");
    town_m_any_npcs = town_method(npc, "AnyNPCs", 1);
    town_m_spawn_town = town_method(world, "SpawnTownNPC", 3);
    town_m_select_town = town_method(world, "IsThereASpawnablePrioritizedTownNPC", 2);
    town_f_best_x = town_field(world, "bestX");
    town_f_best_y = town_field(world, "bestY");
    const char *room_args[] = {"npc1ByType", "npc2"};
    patch_handle_t room_rule = rooms ? town_keep(patchlib_type_get_method_by_param_names(
        rooms, "CanNPCsLiveWithEachOther", 2, room_args)) : PATCH_NULL;
#if !defined(__ANDROID__)
    town_f_npc_count = town_field(npc_ids, "Count");
    if (!town_f_npc_count)
        room_rule = PATCH_NULL;
#endif
    town_arrival_ready = nearby_ok && town_f_net_mode && town_f_category && town_f_spawn_timer && town_f_candidates && town_f_prioritized &&
        town_f_room_manager && town_f_has_room && town_f_is_town_pet && town_m_any_npcs &&
        town_f_day_time && town_f_eclipse && town_f_invasion_type && town_f_best_x && town_f_best_y && town_m_select_town &&
        town_hook(room_rule, town_room_compatibility_prefix, NULL) &&
        town_hook(town_m_spawn_town, town_candidate_room_scan_prefix, town_candidate_room_scan_postfix) &&
        town_hook(town_method(main, "UpdateTime_SpawnTownNPCs", 0), town_candidate_update_prefix, town_candidate_update_postfix);

    town_m_local_player = town_method(main, "get_LocalPlayer", 0);
    town_f_main_instance = town_field(main, "instance");
    town_m_open_shop = town_method(main, "OpenShop", 1);
    town_m_set_shop = town_method(main, "SetNPCShopIndex", 1);
#if defined(__ANDROID__)
    town_m_shops = town_method(main, "get_shop", 0);
    const bool shops_ready = town_m_shops != PATCH_NULL;
#else
    town_f_shops = town_field(main, "shop");
    const bool shops_ready = town_f_shops != PATCH_NULL;
#endif
    town_f_price = town_field(item, "shopCustomPrice");
    town_f_shop_item = town_field(item, "isAShopItem");
    town_m_defaults = town_method(item, "SetDefaults", 2);
#if defined(__ANDROID__)
    patch_handle_t storage = town_keep(patchlib_type_get_type("Terraria", "InventoryStorage"));
#else
    patch_handle_t storage = town_keep(patchlib_type_get_type("Terraria", "Chest"));
#endif
    town_f_stock = town_field(storage, "item");
    bool stock_ready = shops_ready && town_f_npcs && town_m_local_player && town_f_main_instance && town_m_open_shop && town_m_set_shop &&
        town_f_price && town_f_shop_item && town_m_defaults && town_f_stock &&
        town_hook(town_method(storage, "SetupShop", 1), NULL, town_stock_postfix);
#if defined(__ANDROID__)
    patch_handle_t head_ids = town_keep(patchlib_type_get_type("Terraria.ID", "NPCHeadID"));
    patch_handle_t head_sets = head_ids ? town_keep(patchlib_type_get_inner_type(head_ids, "Sets")) : PATCH_NULL;
    town_f_head_order = town_field(head_sets, "HeadListOrder");
    town_f_talk = town_field(player, "talkNPC");
    patch_handle_t dialogue = town_keep(patchlib_type_get_type("", "GUINPCDialogue"));
    town_f_option_count = town_field(dialogue, "NumberOfOptions");
    patch_handle_t layout = town_keep(patchlib_type_get_type("", "NPCDialogue_Layout"));
    patch_handle_t icons = layout ? town_keep(patchlib_type_get_inner_type(layout, "Icons_Layout")) : PATCH_NULL;
    patch_handle_t texture = town_keep(patchlib_type_get_type("", "Texture_Layout"));
    patch_handle_t language = town_keep(patchlib_type_get_type("Terraria.Localization", "Language"));
    town_f_layout = town_field(layout, "Instance");
    town_f_icons = town_field(layout, "Icons");
    town_f_shop_icon = town_field(icons, "ShopIcon");
    town_m_icon_texture = town_method(texture, "get_Texture", 0);
    town_m_label = town_method(language, "GetTextValue", 1);
    patch_handle_t gui = town_keep(patchlib_type_get_type("", "GUIInstance"));
    patch_handle_t pages = town_keep(patchlib_type_get_type("", "GUIPageIcons"));
    town_f_gui = town_field(gui, "Active");
    town_f_pages = town_field(gui, "GUIPageIcons");
    town_m_page_selected = town_method(pages, "IsPageSelected", 1);
    town_m_open_pages = town_method(pages, "OpenUI", 2);
    town_shop_ready = stock_ready && nearby_ok && town_f_talk && town_f_option_count && town_f_layout && town_f_icons && town_f_shop_icon &&
        town_f_gui && town_f_pages && town_m_page_selected && town_m_open_pages &&
        town_m_icon_texture && town_m_label &&
        town_hook(town_method(dialogue, "SetupButtonText", 6), NULL, town_shop_button_postfix) &&
        town_hook(town_method(dialogue, "Option1Clicked", 1), town_shop_click_prefix, NULL);

    patch_handle_t entity = town_keep(patchlib_type_get_type("Terraria", "Entity"));
    patch_handle_t quick = town_keep(patchlib_type_get_type("", "GUIQuickActionButton"));
    town_m_mouse_world = town_method(main, "get_MouseWorld", 0);
    town_m_inventory_open = town_method(main, "get_playerInventory", 0);
    town_f_position = town_field(entity, "position");
    town_f_width = town_field(entity, "width");
    town_f_height = town_field(entity, "height");
    town_chat_ready = town_chat_ready && town_f_head_order && town_f_npcs && town_m_local_player && town_m_mouse_world &&
        town_m_inventory_open && town_f_position && town_f_width && town_f_height &&
        town_hook(town_method(quick, "GetMouseNPC", 1), NULL, town_target_postfix);
#else
    town_m_talk = town_method(player, "get_talkNPC", 0);
    patch_handle_t interactions = town_keep(patchlib_type_get_type("Terraria.GameContent", "NPCInteractions"));
    patch_handle_t actions = interactions ? town_keep(patchlib_type_get_inner_type(interactions, "Actions")) : PATCH_NULL;
    patch_handle_t action = actions ? town_keep(patchlib_type_get_inner_type(actions, "OpenShop")) : PATCH_NULL;
    town_f_action_index = town_field(action, "_shopIndex");
    town_m_register_shop = town_method(interactions, "Shop", 3);
    town_shop_ready = stock_ready && nearby_ok && town_m_talk && town_f_action_index && town_m_register_shop &&
        town_hook(town_method(action, "Condition", 0), town_shop_condition_prefix, NULL) &&
        town_hook(town_method(action, "Interact", 0), town_shop_interact_prefix, NULL) &&
        town_hook(town_method(interactions, "Initialize", 0), NULL, town_register_desktop_shop);
#endif
}

void npc_town_init(void) {
    tefstd_vector_init(&town_towns, sizeof(town_entry_t));
    tefstd_vector_init(&town_handles, sizeof(patch_handle_t));
    tefstd_vector_init(&town_hooks, sizeof(patch_hook_id_t));
}

void npc_town_destroy(void) {
    for (size_t i = 0; i < tefstd_vector_size(&g_terraria_npc_registry); ++i) {
        terraria_npc_handle_t **npc = tefstd_vector_at(&g_terraria_npc_registry, i);
        if (npc) forget_named_npc_loot(*npc);
    }
    for (size_t i = tefstd_vector_size(&town_hooks); i-- > 0;)
        patchlib_uninstall_hook(*(patch_hook_id_t *)tefstd_vector_at(&town_hooks, i));
    for (size_t i = tefstd_vector_size(&town_handles); i-- > 0;)
        patchlib_free(*(patch_handle_t *)tefstd_vector_at(&town_handles, i));
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        town_free_named_shop(entry);
        patchlib_free(entry->biome_database);
#if defined(__ANDROID__)
        patchlib_object_unroot(entry->head_root);
#endif
    }
    tefstd_vector_destroy(&town_hooks);
    tefstd_vector_destroy(&town_handles);
    tefstd_vector_destroy(&town_towns);
    town_ready = town_chat_ready = town_shop_ready = town_arrival_ready = false;
    town_biome_hooks_ready = false;
    town_candidate_limit = 0;
#if !defined(__ANDROID__)
    town_desktop_shop_registered = false;
#endif
}

void npc_town_forget(terraria_npc_handle_t *npc) {
    forget_named_npc_loot(npc);
    for (size_t i = 0; i < tefstd_vector_size(&town_towns); ++i) {
        town_entry_t *entry = tefstd_vector_at(&town_towns, i);
        if (entry->npc == npc) {
            town_free_named_shop(entry);
            patchlib_free(entry->biome_database);
#if defined(__ANDROID__)
            patchlib_object_unroot(entry->head_root);
#endif
            const int id = npc->runtime_id;
            if (entry->config.can_move_in && id >= terraria_npc_id_get_count() && id < town_candidate_limit) {
                patch_handle_t candidates = town_read_object(town_f_candidates, PATCH_NULL);
                bool no_candidate = false;
                if (candidates && (size_t)id < patchlib_array_length(candidates))
                    patchlib_array_set(candidates, (size_t)id, &no_candidate);
                patchlib_free(candidates);
                if (town_read_int(town_f_prioritized, PATCH_NULL) == id) {
                    int no_priority = 0;
                    patchlib_field_set_value(town_f_prioritized, PATCH_NULL, &no_priority);
                }
            }
            tefstd_vector_erase(&town_towns, i, NULL);
            return;
        }
    }
}

typedef struct npc_loot_entry {
    terraria_npc_handle_t *npc;
    terraria_npc_loot_t *rules;
    size_t count;
    struct npc_loot_entry *next;
} npc_loot_entry_t;

static npc_loot_entry_t *named_loot;

static void forget_named_npc_loot(terraria_npc_handle_t *npc) {
    for (npc_loot_entry_t **link = &named_loot; *link; link = &(*link)->next) {
        npc_loot_entry_t *e = *link;
        if (e->npc != npc) continue;
        *link = e->next;
        for (size_t i = 0; i < e->count; ++i) free((void *)e->rules[i].item_name);
        free(e->rules);
        free(e);
        return;
    }
}

bool terraria_npc_manager_set_loot(terraria_npc_handle_t *npc,
                                    const terraria_npc_loot_t *rules, size_t count) {
    if (!npc || (count && !rules)) return false;
    npc_loot_entry_t *entry = calloc(1, sizeof(*entry));
    if (!entry) return false;
    entry->rules = calloc(count, sizeof(*rules));
    if (count && !entry->rules) { free(entry); return false; }
    for (size_t i = 0; i < count; ++i) {
        if (rules[i].chance_denominator <= 0 || rules[i].chance_numerator < 0 ||
            rules[i].chance_numerator > rules[i].chance_denominator ||
            rules[i].min_stack <= 0 || rules[i].max_stack < rules[i].min_stack) {
            for (size_t j = 0; j < i; ++j) free((void *)entry->rules[j].item_name);
            free(entry->rules); free(entry); return false;
        }
        entry->rules[i] = rules[i];
        if (rules[i].item_name) {
            size_t n = strlen(rules[i].item_name) + 1;
            char *name = malloc(n);
            if (!name) {
                for (size_t j = 0; j < i; ++j) free((void *)entry->rules[j].item_name);
                free(entry->rules); free(entry); return false;
            }
            memcpy(name, rules[i].item_name, n);
            entry->rules[i].item_name = name;
        }
    }
    forget_named_npc_loot(npc);
    entry->npc = npc;
    entry->count = count;
    entry->next = named_loot;
    named_loot = entry;
    return true;
}

static void apply_named_npc_loot(terraria_npc_handle_t *npc, patch_handle_t instance) {
    npc_loot_entry_t *entry = named_loot;
    while (entry && entry->npc != npc) entry = entry->next;
    if (!entry || !instance) return;
    patch_handle_t cls = patchlib_type_get_type("Terraria", "NPC");
    patch_handle_t pos = patchlib_type_get_field(cls, "position");
    patch_handle_t width = patchlib_type_get_field(cls, "width");
    patch_handle_t height = patchlib_type_get_field(cls, "height");
    float xy[2] = {0};
    int w = 0, h = 0;
    if (patchlib_is_valid(pos)) patchlib_field_get_value(pos, instance, xy);
    if (patchlib_is_valid(width)) patchlib_field_get_value(width, instance, &w);
    if (patchlib_is_valid(height)) patchlib_field_get_value(height, instance, &h);
    patchlib_free(pos); patchlib_free(width); patchlib_free(height); patchlib_free(cls);
    for (size_t i = 0; i < entry->count; ++i) {
        const terraria_npc_loot_t *r = &entry->rules[i];
        if (r->condition && !r->condition(npc, instance, i)) continue;
        if (rand() % r->chance_denominator >= r->chance_numerator) continue;
        int id = r->item_name ? terraria_content_resolve(TERRARIA_CONTENT_ITEM, r->item_name) : r->item_id;
        int count = r->min_stack + rand() % (r->max_stack - r->min_stack + 1);
        if (id > 0) terraria_npc_manager_drop_item(id, xy[0] + w * 0.5f, xy[1] + h * 0.5f, count);
    }
}

bool terraria_npc_manager_configure_town(terraria_npc_handle_t *npc,
                                         const terraria_npc_town_config_t *config) {
    if (!npc || !config || !npc->parent_modloader_id || !npc->parent_id ||
        !npc->internal_name || town_find_town(npc) ||
        terraria_npc_manager_find_npc(npc->parent_modloader_id, npc->parent_id, npc->internal_name) != npc ||
        config->shop_count > MAX_TOWN_OFFERS ||
        (config->shop_count && !config->shop) || (config->dialogue_count && !config->dialogue))
        return false;
    if (!town_ready) {
        town_install_town_hooks();
        town_ready = true;
    }
    if (!town_chat_ready || (config->shop_count && !town_shop_ready) ||
        (config->can_move_in && !town_arrival_ready)) {
        TEKLOG_ERROR("城镇 NPC 原版入口不可用：对话=%d 商店=%d 入住=%d",
                     town_chat_ready, town_shop_ready, town_arrival_ready);
        return false;
    }
    for (size_t i = 0; i < config->dialogue_count; ++i)
        if (!config->dialogue[i] || !config->dialogue[i][0])
            return false;
    for (size_t i = 0; i < config->shop_count; ++i) {
        const terraria_npc_shop_offer_t *offer = &config->shop[i];
        /* 0 表示由商店回调解析的物品。 */
        if (offer->item_id < 0 || offer->item_id >= town_vanilla_items ||
            offer->copper <= 0 || offer->copper > 100000000)
            return false;
    }
    const town_entry_t entry = {.npc = npc, .config = *config, .head_index = -1,
                                .reported_priority = -1, .reported_room_result = -1};
    if (!tefstd_vector_push_back(&town_towns, &entry))
        return false;
    npc->spawn_weight = 0;
    return true;
}


bool terraria_npc_manager_set_shop_resolver(
        terraria_npc_handle_t *npc, int (*filter)(terraria_npc_handle_t *, size_t)) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry)
        return false;
    entry->shop_filter = filter;
    return true;
}

bool terraria_npc_manager_set_chat_callback(
        terraria_npc_handle_t *npc,
        const char *(*callback)(terraria_npc_handle_t *, patch_handle_t)) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry)
        return false;
    entry->chat_callback = callback;
    return true;
}

bool terraria_npc_manager_set_biome_affection(
        terraria_npc_handle_t *npc, const char *biome, int level) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry || !biome || entry->biome_database ||
        (level != 100 && level != 50 && level != -50 && level != -100))
        return false;
    for (size_t i = 0; i < 8; ++i) {
        if (strcmp(biome, town_biome_names[i]) == 0) {
            if (!town_install_biome_hooks())
                return false;
            entry->biome_affection[i] = level;
            return true;
        }
    }
    return false;
}

bool terraria_npc_manager_set_shop_price_callback(
        terraria_npc_handle_t *npc,
        int (*callback)(terraria_npc_handle_t *, size_t, int)) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry)
        return false;
    entry->shop_price = callback;
    return true;
}

bool terraria_npc_manager_configure_town_head(
        terraria_npc_handle_t *npc, patch_handle_t (*get_head)(terraria_npc_handle_t *npc)) {
    town_entry_t *entry = town_find_town(npc);
    if (!entry || !get_head || entry->head_index >= 0)
        return false;
    entry->get_head = get_head;
    return true;
}


/* NPC 的救援、图鉴、旗帜与交互。 */

enum {
    RESCUE_ARRAY = TEF_SAVE_TAG(TEF_SAVE_SEG_NPCS, 2, 0x100),
    RESCUE_LOADER = TEF_SAVE_TAG(TEF_SAVE_SEG_NPCS, 2, 1),
    RESCUE_MOD = TEF_SAVE_TAG(TEF_SAVE_SEG_NPCS, 2, 2),
    RESCUE_NAME = TEF_SAVE_TAG(TEF_SAVE_SEG_NPCS, 2, 3),
};

typedef struct {
    patch_handle_t texture;
    bool tried;
#ifdef __ANDROID__
    void *root;
#endif
} outline_frame_t;

typedef struct {
    terraria_npc_handle_t *npc;
    terraria_npc_extra_config_t cfg;
    char *credit_id;
    int auto_kind;      /* 1 敌怪、2 小动物、3 城镇 */
    int banner_index;   /* -1 表示未分配 */
    bool rescued;
    patch_handle_t normal_texture, shimmer_texture;
#ifdef __ANDROID__
    void *normal_root, *shimmer_root;
#endif
    bool shimmer_texture_tried;
    outline_frame_t *outline_frames;
    int outline_frame_count;
    terraria_npc_drop_info_t *resolved_drops;
    char *outline_path;
} extra_entry_t;

static tefstd_vector_t extra_g_entries, extra_g_handles, extra_g_hooks;
static bool extra_g_initialized;
static bool extra_s_world_hooks_installed;
static int extra_s_banner_base = 293, extra_s_banner_total = 293;
static bool extra_s_banner_base_ready;
#ifdef __ANDROID__
static bool extra_s_has_outline;
#endif
static bool extra_s_has_shimmer_texture;
static int extra_s_rescue_chat_slot = -1;
static extra_entry_t *extra_s_rescue_chat_entry;
#if defined(__ANDROID__)
static patch_handle_t extra_g_smart_cand_obj = PATCH_NULL;
#else
static patch_handle_t extra_f_smart_x, extra_f_smart_projectile, extra_f_smart_potion;
#endif

static patch_handle_t extra_npc_cls, extra_f_type, extra_f_active, extra_f_town, extra_f_ai_style;
static patch_handle_t extra_f_friendly, extra_f_homeless, extra_f_damage, extra_f_def_damage, extra_f_net_update;
static patch_handle_t extra_f_catch_item, extra_f_catch_counter, extra_f_release_owner;
static patch_handle_t extra_f_pos, extra_f_width, extra_f_height, extra_f_who;
static patch_handle_t extra_f_life_max, extra_f_main_npcs, extra_f_main_players, extra_f_net_mode;
static patch_handle_t extra_f_npc_catchable;
static patch_handle_t extra_f_player_active, extra_f_player_talk, extra_f_player_who;
static patch_handle_t extra_m_set_talk;
static _Thread_local bool extra_closing_chat;
static patch_handle_t extra_f_variation, extra_f_npc_textures, extra_f_shimmer_town;
static patch_handle_t extra_f_language_instance, extra_m_active_culture, extra_f_culture_id;
static patch_handle_t extra_f_given_name, extra_f_unique_info, extra_f_world_random, extra_m_random_next;
static patch_handle_t extra_f_shimmer_npc, extra_f_shimmer_item, extra_f_bound_town, extra_f_kills_to_banner;
static patch_handle_t extra_f_my_player, extra_m_get_my_player, extra_f_chat_text, extra_m_set_chat_text, extra_m_get_chat;
static patch_handle_t extra_m_can_release, extra_m_transform_bound, extra_m_captured_item;
static patch_handle_t extra_f_captured_create_tile;
static patch_handle_t extra_f_bestiary_tracker, extra_f_kills_tracker, extra_m_register_kill;
static patch_handle_t extra_f_npc_search;
#ifdef __ANDROID__
static patch_handle_t extra_f_hide, extra_f_frame, extra_f_screen_pos, extra_m_screen_pos_get, extra_f_sprite_batch;
static patch_handle_t extra_f_magic_pixel, extra_m_asset_value, extra_m_sb_draw, extra_m_mouse_world;
static patch_handle_t extra_m_smart_npc, extra_m_smart_genuine;
#else
static patch_handle_t extra_f_smart_npc, extra_f_smart_genuine;
#endif

static patch_handle_t extra_keep(patch_handle_t handle) {
    if (!handle || tefstd_vector_push_back(&extra_g_handles, &handle))
        return handle;
    patchlib_free(handle);
    return PATCH_NULL;
}

static patch_handle_t extra_field(patch_handle_t cls, const char *name) {
    return cls && patchlib_is_valid(cls)
            ? extra_keep(patchlib_type_get_field(cls, name)) : PATCH_NULL;
}

static patch_handle_t extra_method(patch_handle_t cls, const char *name, int count) {
    return cls && patchlib_is_valid(cls)
            ? extra_keep(patchlib_type_get_method_by_param_count(cls, name, count))
            : PATCH_NULL;
}

static void extra_add_hook(patch_handle_t target, prefix_callback_t pre, postfix_callback_t post) {
    if (!patchlib_is_valid(target))
        return;
    patch_hook_id_t id = patchlib_install_prepost_hook(target, pre, post);
    if (id == PATCH_HOOK_INVALID_ID) {
        TEKLOG_ERROR("npc extra: hook install failed");
        return;
    }
    tefstd_vector_push_back(&extra_g_hooks, &id);
}

/* 按参数名/个数之外再核对参数类型名，避免同参数数重载误绑。 */
static patch_handle_t extra_method_by_param_type(patch_handle_t cls, const char *name,
                                           int count, int param_index,
                                           const char *type_name) {
    if (!patchlib_is_valid(cls))
        return PATCH_NULL;
    tefstd_vector_t methods;
    tefstd_vector_init(&methods, sizeof(patch_handle_t));
    patch_handle_t found = PATCH_NULL;
    if (!patchlib_type_get_methods(cls, true, &methods))
        return PATCH_NULL;
    for (size_t i = 0; i < methods.size && !found; ++i) {
        patch_handle_t m = *(patch_handle_t *)tefstd_vector_at(&methods, i);
        if (!patchlib_is_valid(m) || !patchlib_method_get_name(m) ||
            strcmp(patchlib_method_get_name(m), name) != 0 ||
            patchlib_method_get_param_count(m) != count)
            continue;
        patch_method_signature_t sig;
        if (!patchlib_method_get_signature(m, &sig))
            continue;
        patch_handle_t t = (param_index >= 0 &&
                            (size_t) param_index < sig.arg_type_handles.size)
                ? *(patch_handle_t *)tefstd_vector_at(&sig.arg_type_handles, param_index)
                : PATCH_NULL;
        const char *tn = patchlib_is_valid(t) ? patchlib_type_get_name(t) : NULL;
        if (tn && strcmp(tn, type_name) == 0)
            found = m;
        patchlib_method_signature_free(&sig);
    }
    for (size_t i = 0; i < methods.size; ++i) {
        patch_handle_t m = *(patch_handle_t *)tefstd_vector_at(&methods, i);
        if (m != found && patchlib_is_valid(m))
            patchlib_free(m);
    }
    tefstd_vector_destroy(&methods);
    return found ? extra_keep(found) : PATCH_NULL;
}

static int extra_read_int(patch_handle_t f, patch_handle_t obj) {
    int v = 0;
    if (patchlib_is_valid(f) && (obj || patchlib_field_is_static(f)))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static bool extra_read_bool(patch_handle_t f, patch_handle_t obj) {
    bool v = false;
    if (patchlib_is_valid(f) && (obj || patchlib_field_is_static(f)))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static patch_handle_t extra_read_obj(patch_handle_t f, patch_handle_t obj) {
    patch_handle_t v = PATCH_NULL;
    if (patchlib_is_valid(f))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static patch_handle_t extra_static_array(patch_handle_t f) {
    return extra_read_obj(f, PATCH_NULL);
}

static int extra_net_mode(void) {
    return extra_read_int(extra_f_net_mode, PATCH_NULL);
}

static extra_entry_t *extra_find_entry(const terraria_npc_handle_t *npc) {
    if (!npc)
        return NULL;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->npc == npc)
            return e;
    }
    return NULL;
}

static char *extra_make_credit_id(const terraria_npc_handle_t *npc) {
    const char *fmt = "TEF.NPC/%s/%s/%s";
    const int n = snprintf(NULL, 0, fmt, npc->parent_modloader_id,
                           npc->parent_id, npc->internal_name);
    if (n < 0)
        return NULL;
    char *s = malloc((size_t) n + 1);
    if (s)
        snprintf(s, (size_t) n + 1, fmt, npc->parent_modloader_id,
                 npc->parent_id, npc->internal_name);
    return s;
}

static extra_entry_t *extra_ensure_entry(terraria_npc_handle_t *npc) {
    extra_entry_t *e = extra_find_entry(npc);
    if (e)
        return e;
    e = calloc(1, sizeof(*e));
    if (!e)
        return NULL;
    e->npc = npc;
    e->cfg.shimmer_to_npc = -1;
    e->cfg.shimmer_to_item = -1;
    e->cfg.bestiary_flavor_text = false;
    e->auto_kind = 1;
    e->banner_index = -1;
    e->credit_id = extra_make_credit_id(npc);
    if (!tefstd_vector_push_back(&extra_g_entries, &e)) {
        free(e->credit_id);
        free(e);
        return NULL;
    }
    return e;
}

static void extra_set_int_array_slot(patch_handle_t f, int index, int value) {
    if (index < 0 || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = extra_static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_set(arr, (size_t) index, &value);
    patchlib_free(arr);
}

static void extra_set_bool_array_slot(patch_handle_t f, int index, bool value) {
    if (index < 0 || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = extra_static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_set(arr, (size_t) index, &value);
    patchlib_free(arr);
}

static bool extra_get_bool_array_slot(patch_handle_t f, int index) {
    bool value = false;
    if (index < 0 || !patchlib_is_valid(f))
        return false;
    patch_handle_t arr = extra_static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_at(arr, (size_t) index, &value);
    patchlib_free(arr);
    return value;
}

static void extra_sync_extra_sets(const extra_entry_t *e) {
    if (!e || e->npc->runtime_id < 0)
        return;
    const int id = e->npc->runtime_id;
    if (extra_f_shimmer_town)
        extra_set_bool_array_slot(extra_f_shimmer_town, id, e->cfg.get_shimmer_texture != NULL);
    if (e->cfg.shimmer_to_npc >= 0)
        extra_set_int_array_slot(extra_f_shimmer_npc, id, e->cfg.shimmer_to_npc);
    if (e->cfg.shimmer_to_item > 0)
        extra_set_int_array_slot(extra_f_shimmer_item, id, e->cfg.shimmer_to_item);
    if (e->cfg.rescue_to_npc > 0)
        extra_set_bool_array_slot(extra_f_bound_town, id, true);
    if (e->cfg.catch_item > 0)
        extra_set_bool_array_slot(extra_f_npc_catchable, id, true);
}

/* 获取 SceneMetrics 实例：PC 是私有静态字段，PE 暴露为同名属性。 */
static patch_handle_t extra_scene_metrics_instance(const char *name) {
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    if (!patchlib_is_valid(main_cls))
        return PATCH_NULL;
    patch_handle_t inst = PATCH_NULL;
    patch_handle_t prop = patchlib_type_get_property(main_cls, name);
    if (patchlib_is_valid(prop)) {
        patch_handle_t getter = patchlib_property_get_get_method(prop);
        if (patchlib_is_valid(getter))
            patchlib_method_invoke_args(getter, PATCH_NULL, &inst, NULL);
        patchlib_free(getter);
        patchlib_free(prop);
    }
    if (!patchlib_is_valid(inst)) {
        patch_handle_t f = patchlib_type_get_field(main_cls, name);
        if (patchlib_is_valid(f)) {
            patchlib_field_get_value(f, PATCH_NULL, &inst);
            patchlib_free(f);
        }
    }
    patchlib_free(main_cls);
    return inst;
}

static void extra_resize_instance_array(patch_handle_t obj, patch_handle_t f, size_t want) {
    if (!patchlib_is_valid(obj) || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = extra_read_obj(f, obj);
    if (patchlib_is_valid(arr) && patchlib_array_length(arr) < want) {
        patch_handle_t bigger = patchlib_array_resize(arr, want, NULL);
        if (patchlib_is_valid(bigger))
            patchlib_field_set_value(f, obj, &bigger);
        patchlib_free(bigger);
    }
    patchlib_free(arr);
}

static void extra_sync_banners(void) {
    patch_handle_t bs = patchlib_type_get_type("Terraria.GameContent", "BannerSystem");
    if (!patchlib_is_valid(bs))
        return;
    static patch_handle_t f_max, f_kill, f_claim, f_new, f_metric_buff;
    static patch_handle_t f_ui_banner, f_ui_squashed;
    if (!f_ui_banner) {
        patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
        if (patchlib_is_valid(main_cls)) {
            f_ui_banner = extra_field(main_cls, "bannerUI");
            patch_handle_t b_type = patchlib_field_get_type_handle(f_ui_banner);
            if (patchlib_is_valid(b_type)) {
                f_ui_squashed = extra_field(b_type, "_squashedItemTypesToShow");
                patchlib_free(b_type);
            }
            patchlib_free(main_cls);
        }
    }
    if (!f_max) {
        f_max = extra_field(bs, "MaxBannerTypes");
        f_kill = extra_field(bs, "killCount");
        f_claim = extra_field(bs, "claimableBanners");
        f_new = extra_field(bs, "newBanner");
    }
    if (!extra_s_banner_base_ready) {
        int max_banners = 0;
        patchlib_field_get_value(f_max, PATCH_NULL, &max_banners);
        if (max_banners > 0)
            extra_s_banner_base = max_banners;
        extra_s_banner_base_ready = true;
    }

    int count = 0;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->cfg.banner_item > 0 && e->npc->runtime_id >= 0) {
            e->banner_index = extra_s_banner_base + count;
            count++;
            extra_set_int_array_slot(extra_f_kills_to_banner, e->cfg.banner_item,
                               e->cfg.kills_to_banner > 0 ? e->cfg.kills_to_banner : 50);
        } else if (e) {
            e->banner_index = -1;
        }
    }
    extra_s_banner_total = extra_s_banner_base + count;
    const size_t total = (size_t) extra_s_banner_total;

    const patch_handle_t array_fields[3] = {f_kill, f_claim, f_new};
    for (int i = 0; i < 3; ++i) {
        if (!patchlib_is_valid(array_fields[i]))
            continue;
        patch_handle_t arr = extra_static_array(array_fields[i]);
        if (patchlib_is_valid(arr) && patchlib_array_length(arr) < total) {
            patch_handle_t bigger = patchlib_array_resize(arr, total, NULL);
            if (patchlib_is_valid(bigger)) {
                patchlib_field_set_value(array_fields[i], PATCH_NULL, &bigger);
                patchlib_free(bigger);
            }
        }
        patchlib_free(arr);
    }
    static bool max_attempted = false;
    if (patchlib_is_valid(f_max) && !max_attempted) {
        int max_value = extra_s_banner_total;
        patchlib_field_set_value(f_max, PATCH_NULL, &max_value);
        max_attempted = true;
    }

    /* 玩家 HasNPCBannerBuff 按 BannerID 直接索引 NPCBannerBuff，必须同步扩容。 */
    const char *metric_names[2] = {"_playerSceneMetrics", "_cameraSceneMetrics"};
    for (int i = 0; i < 2; ++i) {
        patch_handle_t inst = extra_scene_metrics_instance(metric_names[i]);
        if (patchlib_is_valid(inst)) {
            patch_handle_t cls = (patch_handle_t) il2cpp_object_get_class(inst);
            if (!f_metric_buff)
                f_metric_buff = extra_field(cls, "NPCBannerBuff");
            extra_resize_instance_array(inst, f_metric_buff, total);
        }
        patchlib_free(inst);
    }

    /* PC 旗帜领取面板的显示缓存固定 400 格，超出时需扩容。 */
    patch_handle_t ui = extra_read_obj(f_ui_banner, PATCH_NULL);
    if (patchlib_is_valid(ui) && patchlib_is_valid(f_ui_squashed)) {
        patch_handle_t arr = extra_read_obj(f_ui_squashed, ui);
        const size_t need = total > 400 ? total : 0;
        if (patchlib_is_valid(arr) && need && patchlib_array_length(arr) < need) {
            patch_handle_t bigger = patchlib_array_resize(arr, need, NULL);
            if (patchlib_is_valid(bigger))
                patchlib_field_set_value(f_ui_squashed, ui, &bigger);
            patchlib_free(bigger);
        }
        patchlib_free(arr);
    }
    patchlib_free(ui);
    patchlib_free(bs);
}

void npc_extra_resize(int base, int total) {
    (void) base;
    (void) total;
    extra_sync_banners();
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        extra_sync_extra_sets(e);
    }
}

static bool extra_banner_by_index(int banner, extra_entry_t **out) {
    if (banner < extra_s_banner_base || banner >= extra_s_banner_total)
        return false;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->banner_index == banner) {
            if (out) *out = e;
            return true;
        }
    }
    return false;
}

static bool extra_npc_to_banner_prefix(patch_handle_t self, void **args,
                                 const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    if (!args || !args[0] || !result)
        return false;
    const int type = *(const int *) args[0];
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->banner_index >= 0 && e->npc->runtime_id == type) {
            *(int *) result = e->banner_index;
            return true;
        }
    }
    return false;
}

static bool extra_banner_to_item_prefix(patch_handle_t self, void **args,
                                  const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    extra_entry_t *e = NULL;
    if (!args || !args[0] || !result ||
        !extra_banner_by_index(*(const int *) args[0], &e) || !e)
        return false;
    *(int *) result = e->cfg.banner_item;
    return true;
}

static bool extra_banner_to_npc_prefix(patch_handle_t self, void **args,
                                 const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    extra_entry_t *e = NULL;
    if (!args || !args[0] || !result ||
        !extra_banner_by_index(*(const int *) args[0], &e) || !e)
        return false;
    *(int *) result = e->npc->runtime_id;
    return true;
}

/* 自定义物品作为捕获物时，用原版 DefaultToCapturedCritter 绑定 makeNPC。 */
static void extra_item_set_defaults_postfix(patch_handle_t inst, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) result; (void) sig;
    if (!inst || !args || !args[0] || !patchlib_is_valid(extra_m_captured_item))
        return;
    const int item_type = *(const int *) args[0];
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->cfg.catch_item == item_type && item_type > 0 &&
            e->npc->runtime_id > 0) {
            short npc_type = (short) e->npc->runtime_id;
            void *cargs[] = {&npc_type};
            if (patchlib_method_invoke_args(extra_m_captured_item, inst, NULL, cargs) &&
                patchlib_is_valid(extra_f_captured_create_tile)) {
                /* 保留 makeNPC 释放流程，去掉自定义捕获物的原版小动物锚点预览。 */
                int no_tile = -1;
                patchlib_field_set_value(extra_f_captured_create_tile, inst, &no_tile);
            }
            return;
        }
    }
}

void npc_extra_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance) {
    if (!npc || !patchlib_is_valid(instance))
        return;
    extra_entry_t *e = extra_find_entry(npc);
    extra_sync_extra_sets(e);

    const int type = npc->runtime_id;
    int catch_item = extra_read_int(extra_f_catch_item, instance);
    if (e && e->cfg.catch_item > 0) {
        short value = (short) (e->cfg.catch_item > 32767 ? 32767 : e->cfg.catch_item);
        catch_item = value;
        patchlib_field_set_value(extra_f_catch_item, instance, &value);
    }
    if (catch_item > 0) {
        extra_set_bool_array_slot(extra_f_npc_catchable, type, true);
        bool yes = true;
        int counter = 90;
        patchlib_field_set_value(extra_f_friendly, instance, &yes);
        if (patchlib_is_valid(extra_f_catch_counter))
            patchlib_field_set_value(extra_f_catch_counter, instance, &counter);
    }

    if (e && e->cfg.rescue_to_npc > 0) {
        int zero = 0, style_zero = 0;
        bool yes = true;
        patchlib_field_set_value(extra_f_ai_style, instance, &style_zero);
        patchlib_field_set_value(extra_f_town, instance, &yes);
        patchlib_field_set_value(extra_f_friendly, instance, &yes);
        patchlib_field_set_value(extra_f_homeless, instance, &yes);
        patchlib_field_set_value(extra_f_damage, instance, &zero);
        patchlib_field_set_value(extra_f_def_damage, instance, &zero);
        extra_set_bool_array_slot(extra_f_bound_town, type, true);
    }
}

static void extra_update_catchable_immunity(patch_handle_t inst) {
    if (!patchlib_is_valid(extra_f_catch_item) || !patchlib_is_valid(extra_f_catch_counter) ||
        !patchlib_is_valid(extra_f_release_owner))
        return;
    short catch_item = 0, release_owner = 0;
    patchlib_field_get_value(extra_f_catch_item, inst, &catch_item);
    if (catch_item <= 0)
        return;
    patchlib_field_get_value(extra_f_release_owner, inst, &release_owner);
    int counter = extra_read_int(extra_f_catch_counter, inst);
    if (release_owner != 255)
        counter = 0;
    bool old_friendly = extra_read_bool(extra_f_friendly, inst);
    bool friendly = counter > 0;
    if (counter > 0)
        counter--;
    patchlib_field_set_value(extra_f_catch_counter, inst, &counter);
    if (friendly != old_friendly) {
        patchlib_field_set_value(extra_f_friendly, inst, &friendly);
        if (patchlib_is_valid(extra_f_net_update)) {
            bool yes = true;
            patchlib_field_set_value(extra_f_net_update, inst, &yes);
        }
    }
}

static int extra_local_player_index(void) {
    if (extra_f_my_player)
        return extra_read_int(extra_f_my_player, PATCH_NULL);
    int local = -1;
    if (extra_m_get_my_player)
        patchlib_method_invoke_args(extra_m_get_my_player, PATCH_NULL, &local, NULL);
    return local;
}

/* 变形后刷新发起救援的玩家的本地对话。 */
static void extra_refresh_rescue_chat(extra_entry_t *entry, patch_handle_t npc, int player_index) {
    if (extra_local_player_index() != player_index || !extra_m_get_chat)
        return;

    const terraria_npc_handle_t *type = entry->npc;
    const char *format = "npc_rescue_thanks_%s_%s.%s";
    const int length = snprintf(NULL, 0, format, type->parent_modloader_id,
                                type->parent_id, type->internal_name);
    char *key = length >= 0 ? malloc((size_t)length + 1) : NULL;
    patch_handle_t text = PATCH_NULL;
    if (key) {
        snprintf(key, (size_t)length + 1, format, type->parent_modloader_id,
                 type->parent_id, type->internal_name);
        patch_handle_t localized = terraria_language_manager_get_localized_text(key);
        static patch_handle_t getter;
        if (!getter)
            getter = extra_method(extra_keep(patchlib_type_get_type("Terraria.Localization", "LocalizedText")), "get_Value", 0);
        if (localized && getter)
            patchlib_method_invoke_args(getter, localized, &text, NULL);
        char *value = text ? patchlib_string_cstr(text) : NULL;
        if (!value || !*value || strcmp(value, key) == 0) {
            patchlib_free(text);
            text = PATCH_NULL;
        }
        free(value);
        patchlib_free(localized);
        free(key);
    }
    if (!text)
        patchlib_method_invoke_args(extra_m_get_chat, npc, &text, NULL);
    if (text) {
        if (extra_f_chat_text)
            patchlib_field_set_value(extra_f_chat_text, PATCH_NULL, &text);
        else if (extra_m_set_chat_text) {
            void *args[] = {&text};
            patchlib_method_invoke_args(extra_m_set_chat_text, PATCH_NULL, NULL, args);
        }
    }
    patchlib_free(text);
}

static bool extra_rescue_bound_npc(extra_entry_t *entry, patch_handle_t npc, int player) {
    if (!entry || entry->cfg.rescue_to_npc <= 0 || extra_net_mode() == 1 ||
        (entry->cfg.rescue_once && entry->rescued) || !extra_m_transform_bound)
        return false;

    int target = entry->cfg.rescue_to_npc;
    void *args[] = {&player, &target};
    patchlib_method_invoke_args(extra_m_transform_bound, npc, NULL, args);
    if (extra_read_int(extra_f_type, npc) != target) {
        TEKLOG_DEBUG("npc rescue: slot %d did not transform to type %d",
                    extra_read_int(extra_f_who, npc), target);
        return false;
    }
    if (entry->cfg.rescue_once)
        entry->rescued = true;
    return true;
}

static void extra_rescue_talk_postfix(patch_handle_t player, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void)result;
    (void)sig;
    if (!player || !args || !args[0] || extra_closing_chat)
        return;
    const int slot = *(int *)args[0];
    if (slot >= 0) {
        patch_handle_t npcs = extra_read_obj(extra_f_main_npcs, PATCH_NULL);
        patch_handle_t npc = PATCH_NULL;
        if (npcs && (size_t)slot < patchlib_array_length(npcs))
            patchlib_array_at(npcs, (size_t)slot, &npc);
        if (npc) {
            extra_entry_t *entry = extra_find_entry(terraria_npc_manager_get_npc(
                    extra_read_int(extra_f_type, npc)));
            if (entry && entry->cfg.on_interact) {
                entry->cfg.on_interact(entry->npc, npc, player);
                if (entry->cfg.close_interaction_chat && extra_m_set_talk) {
                    int none = -1;
                    void *close_args[] = {&none};
                    extra_closing_chat = true;
                    patchlib_method_invoke_args(extra_m_set_talk, player, NULL, close_args);
                    extra_closing_chat = false;
                }
            }
        }
        patchlib_free(npc);
        patchlib_free(npcs);
    }
    const int index = extra_f_player_who ? extra_read_int(extra_f_player_who, player) : -1;
    if (index < 0 || index >= 255)
        return;
    const bool local = extra_local_player_index() == index;
    const bool client = extra_net_mode() == 1;
    /* 本地原版会在 SetTalkNPC 返回后写入初始台词，由 AI 在变形后刷新。 */
    if ((client && !local) || (!client && local))
        return;
    if (local && slot != extra_s_rescue_chat_slot) {
        extra_s_rescue_chat_entry = NULL;
        extra_s_rescue_chat_slot = -1;
    }
    if (slot < 0)
        return;
    patch_handle_t npcs = extra_read_obj(extra_f_main_npcs, PATCH_NULL);
    patch_handle_t npc = PATCH_NULL;
    if (npcs && (size_t)slot < patchlib_array_length(npcs))
        patchlib_array_at(npcs, (size_t)slot, &npc);
    if (npc && extra_read_bool(extra_f_active, npc)) {
        const int type = extra_read_int(extra_f_type, npc);
        extra_entry_t *entry = extra_find_entry(terraria_npc_manager_get_npc(type));
        if (client) {
            /* 原版先同步 NPC 变形，再回发该救援者的对话目标。 */
            if (extra_s_rescue_chat_entry && type == extra_s_rescue_chat_entry->cfg.rescue_to_npc) {
                extra_refresh_rescue_chat(extra_s_rescue_chat_entry, npc, index);
                extra_s_rescue_chat_entry = NULL;
                extra_s_rescue_chat_slot = -1;
            } else if (entry && entry->cfg.rescue_to_npc > 0) {
                extra_s_rescue_chat_entry = entry;
                extra_s_rescue_chat_slot = slot;
            }
        } else {
            extra_rescue_bound_npc(entry, npc, index);
        }
    }
    patchlib_free(npc);
    patchlib_free(npcs);
}

void npc_extra_ai_post(terraria_npc_handle_t *npc, patch_handle_t instance) {
    if (!npc || !patchlib_is_valid(instance))
        return;
    extra_entry_t *e = extra_find_entry(npc);
    if (!e)
        return;
    extra_update_catchable_immunity(instance);

    if (e->cfg.rescue_to_npc <= 0 || extra_net_mode() == 1 ||
        (e->cfg.rescue_once && e->rescued) || !patchlib_is_valid(extra_m_transform_bound))
        return;
    const int who = extra_read_int(extra_f_who, instance);
    if (who < 0)
        return;
    patch_handle_t players = extra_read_obj(extra_f_main_players, PATCH_NULL);
    if (!patchlib_is_valid(players)) {
        patchlib_free(players);
        return;
    }
    const size_t count = patchlib_array_length(players);
    for (int i = 0; i < 255 && (size_t) i < count; ++i) {
        patch_handle_t p = PATCH_NULL;
        patchlib_array_at(players, (size_t) i, &p);
        if (!patchlib_is_valid(p)) {
            patchlib_free(p);
            continue;
        }
        const bool active = extra_read_bool(extra_f_player_active, p);
        const int talk = extra_read_int(extra_f_player_talk, p);
        patchlib_free(p);
        if (active && talk == who) {
            if (extra_rescue_bound_npc(e, instance, i))
                extra_refresh_rescue_chat(e, instance, i);
            break;
        }
    }
    patchlib_free(players);
}

bool npc_extra_spawn_allowed(const terraria_npc_handle_t *npc) {
    extra_entry_t *e = extra_find_entry(npc);
    if (!e || e->cfg.rescue_to_npc <= 0)
        return true;
    return !e->cfg.rescue_once || !e->rescued;
}

bool terraria_npc_manager_is_npc_rescued(int runtime_id) {
    extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(runtime_id));
    return e && e->rescued;
}

static bool extra_release_npc_prefix(patch_handle_t self, void **args,
                               const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    if (!args || !args[0] || !args[1] || !args[2] || !args[4] || !result)
        return false;
    const int type = *(const int *) args[2];
    if (type < terraria_npc_id_get_count() || !terraria_npc_manager_get_npc(type))
        return false;
    if (extra_net_mode() == 1)
        return false; /* 客机分支原版只发消息 71，保留原样 */

    bool allowed = extra_get_bool_array_slot(extra_f_npc_catchable, type);
    if (allowed && patchlib_is_valid(extra_m_can_release)) {
        int who = *(const int *) args[4];
        void *cargs[] = {&who};
        patchlib_method_invoke_args(extra_m_can_release, PATCH_NULL, &allowed, cargs);
    }
    int slot = -1;
    if (allowed) {
        const float x = (float) *(const int *) args[0];
        const float y = (float) *(const int *) args[1];
        slot = terraria_npc_manager_spawn(type, x, y);
        if (slot >= 0) {
            patch_handle_t npcs = extra_read_obj(extra_f_main_npcs, PATCH_NULL);
            patch_handle_t spawned = PATCH_NULL;
            if (patchlib_is_valid(npcs) && (size_t) slot < patchlib_array_length(npcs))
                patchlib_array_at(npcs, (size_t) slot, &spawned);
            if (patchlib_is_valid(spawned)) {
                short owner = (short) *(const int *) args[4];
                if (patchlib_is_valid(extra_f_release_owner))
                    patchlib_field_set_value(extra_f_release_owner, spawned, &owner);
                bool yes = true;
                patchlib_field_set_value(extra_f_net_update, spawned, &yes);
            }
            patchlib_free(spawned);
            patchlib_free(npcs);
        }
    }
    *(int *) result = slot;
    return true;
}

#if defined(__ANDROID__)
static void extra_loot_postfix(patch_handle_t inst, void **args, void *result,
                         const patch_method_signature_t *sig) {
    (void) args; (void) result; (void) sig;
    /* PE 的原版 NPCLoot 会跳过自定义类型的图鉴统计。 */
    if (!inst || extra_net_mode() == 1)
        return;
    const int type = extra_read_int(extra_f_type, inst);
    if (type < terraria_npc_id_get_count())
        return;
    if (patchlib_is_valid(extra_m_register_kill) && patchlib_is_valid(extra_f_bestiary_tracker) &&
        patchlib_is_valid(extra_f_kills_tracker)) {
        patch_handle_t tracker = extra_read_obj(extra_f_bestiary_tracker, PATCH_NULL);
        patch_handle_t kills = extra_read_obj(extra_f_kills_tracker, tracker);
        if (patchlib_is_valid(kills)) {
            void *rargs[] = {&inst};
            patchlib_method_invoke_args(extra_m_register_kill, kills, NULL, rargs);
        }
        patchlib_free(kills);
        patchlib_free(tracker);
    }
}
#endif

/* ---------------- 图鉴样本、credit、条目与掉落展示 ---------------- */

static bool extra_s_samples_ready = false;

static patch_handle_t extra_dict_type_handle(patch_handle_t f) {
    return patchlib_field_get_type_handle(f); /* 调用方负责 patchlib_free */
}

static bool extra_set_dict_kv(patch_handle_t field_h, void *key, void *value,
                        bool key_is_object, bool value_is_object) {
    if (!patchlib_is_valid(field_h))
        return false;
    patch_handle_t dict = extra_read_obj(field_h, PATCH_NULL);
    patch_handle_t dt = extra_dict_type_handle(field_h);
#ifdef __ANDROID__
    /* 泛型字典由 IL2CPP 按实际类型传参，避免直接调用共享泛型方法时写坏对象引用。 */
    patch_handle_t setter = patchlib_is_valid(dict) && patchlib_is_valid(dt)
            ? patchlib_type_get_method_by_param_count(dt, "set_Item", 2) : PATCH_NULL;
    void *exception = NULL;
    bool ok = false;
    if (patchlib_is_valid(setter)) {
        void *args[] = {
            key_is_object ? *(patch_handle_t *)key : key,
            value_is_object ? *(patch_handle_t *)value : value,
        };
        il2cpp_runtime_invoke(setter, dict, args, &exception);
        ok = exception == NULL;
    }
    patchlib_free(setter);
#else
    (void) key_is_object;
    (void) value_is_object;
    const bool ok = patchlib_dictionary_set_value_typed(dict, dt, key, value);
#endif
    patchlib_free(dict);
    patchlib_free(dt);
    return ok;
}

static void extra_populate_content_samples_now(void) {
    if (extra_s_samples_ready)
        return;
    patch_handle_t cs = patchlib_type_get_type("Terraria.ID", "ContentSamples");
    patch_handle_t npc_id_type = patchlib_type_get_type("Terraria.ID", "NPCID");
    if (!patchlib_is_valid(cs)) {
        patchlib_free(cs);
        patchlib_free(npc_id_type);
        return;
    }
    patch_handle_t f_npcs = extra_field(cs, "NpcsByNetId");
    patch_handle_t f_p_by_id = extra_field(cs, "NpcPersistentIdsByNetIds");
    patch_handle_t f_credit = extra_field(cs, "NpcBestiaryCreditIdsByNpcNetIds");
    patch_handle_t f_rev = extra_field(cs, "NpcNetIdsByPersistentIds");
    patch_handle_t f_stars = extra_field(cs, "NpcBestiaryRarityStars");
    patch_handle_t m_stars = extra_method(cs, "GetNPCBestiaryRarityStarsCount", 1);
    patch_handle_t ctor = extra_method(extra_npc_cls, ".ctor", 0);
    patch_handle_t m_defaults = extra_method(extra_npc_cls, "SetDefaults", 2);

    patch_handle_t search = extra_read_obj(extra_f_npc_search, PATCH_NULL);
    patch_handle_t search_cls = patchlib_is_valid(search)
            ? (patch_handle_t) il2cpp_object_get_class(search) : PATCH_NULL;
    patch_handle_t m_contains = search_cls
            ? patchlib_type_get_method_by_param_count(search_cls, "ContainsId", 1)
            : PATCH_NULL;
    patch_handle_t m_add = search_cls
            ? patchlib_type_get_method_by_param_count(search_cls, "Add", 2)
            : PATCH_NULL;
    extra_s_samples_ready = true;

    int added = 0;
    tefstd_vector_t *registry = terraria_npc_manager_get_npcs();
    for (size_t i = 0; i < tefstd_vector_size(registry); ++i) {
        terraria_npc_handle_t **pp = tefstd_vector_at(registry, i);
        if (!pp || !*pp)
            continue;
        terraria_npc_handle_t *h = *pp;
        int id = h->runtime_id;
        if (id < terraria_npc_id_get_count())
            continue;
        extra_entry_t *e = extra_ensure_entry(h);
        if (!e || !e->credit_id)
            continue;

        patch_handle_t sample = PATCH_NULL;
        if (patchlib_is_valid(ctor))
            patchlib_constructor_invoke(ctor, &sample, NULL);
        if (!patchlib_is_valid(sample)) {
            patchlib_free(sample);
            continue;
        }
        bool defaults_ok = false;
        if (patchlib_is_valid(m_defaults)) {
            int type = id;
            _Alignas(16) unsigned char spawn_params[128] = {0};
            void *sargs[] = {&type, spawn_params};
            defaults_ok = patchlib_method_invoke_args(m_defaults, sample, NULL, sargs);
        }
        if (!defaults_ok) {
            /* 兜底：至少保证 type/netID 与注册默认字段正确。 */
            patchlib_field_set_value(extra_f_type, sample, &id);
            patch_handle_t f_net_id = patchlib_type_get_field(extra_npc_cls, "netID");
            if (patchlib_is_valid(f_net_id)) {
                patchlib_field_set_value(f_net_id, sample, &id);
                patchlib_free(f_net_id);
            }
            terraria_content_apply_defaults(TERRARIA_CONTENT_NPC, h, sample);
            if (h->npc_ops.set_defaults)
                h->npc_ops.set_defaults(h, sample);
            npc_town_apply_defaults(h, sample);
            npc_extra_apply_defaults(h, sample);
        }

        bool is_town = extra_read_bool(extra_f_town, sample);
        const int life_max = extra_read_int(extra_f_life_max, sample);
        const int damage = extra_read_int(extra_f_damage, sample);
        e->auto_kind = is_town ? 3 : ((life_max <= 5 && damage == 0) ? 2 : 1);

        int stars = 0;
        if (patchlib_is_valid(m_stars)) {
            void *sargs[] = {&sample};
            patchlib_method_invoke_args(m_stars, PATCH_NULL, &stars, sargs);
        }
        if (stars < 1 || stars > 5) {
            static patch_handle_t f_rarity = PATCH_NULL;
            if (!f_rarity)
                f_rarity = extra_keep(patchlib_type_get_field(extra_npc_cls, "rarity"));
            stars = 1 + extra_read_int(f_rarity, sample);
            if (stars < 1) stars = 1;
            if (stars > 5) stars = 5;
        }
        if (e->cfg.bestiary_stars >= 1 && e->cfg.bestiary_stars <= 5)
            stars = e->cfg.bestiary_stars;

        patch_handle_t credit_str = patchlib_string_create(e->credit_id);
        if (patchlib_is_valid(credit_str)) {
            if (!extra_set_dict_kv(f_npcs, &id, &sample, false, true)) {
                TEKLOG_ERROR("npc bestiary: failed to register NPC sample id=%d", id);
                patchlib_free(credit_str);
                patchlib_free(sample);
                continue;
            }
            extra_set_dict_kv(f_p_by_id, &id, &credit_str, false, true);
            extra_set_dict_kv(f_credit, &id, &credit_str, false, true);
            extra_set_dict_kv(f_rev, &credit_str, &id, true, false);
            extra_set_dict_kv(f_stars, &id, &stars, false, false);
            added++;

            /* NPCID.Search 底层是两个字典，重复 Add 会抛异常，先 ContainsId。 */
            if (patchlib_is_valid(search) && patchlib_is_valid(m_contains) &&
                patchlib_is_valid(m_add)) {
                bool has_id = false;
                void *cargs[] = {&id};
                if (patchlib_method_invoke_args(m_contains, search, &has_id, cargs) &&
                    !has_id) {
                    void *aargs[] = {&credit_str, &id};
                    patchlib_method_invoke_args(m_add, search, NULL, aargs);
                }
            }
            patchlib_free(credit_str);
        }
        patchlib_free(sample);
    }
    patchlib_free(search);
    patchlib_free(m_contains);
    patchlib_free(m_add);
    patchlib_free(cs);
    patchlib_free(npc_id_type);
    TEKLOG_DEBUG("npc bestiary: registered %d custom samples into ContentSamples", added);
}

static int extra_list_count(patch_handle_t list) {
    if (!patchlib_is_valid(list))
        return 0;
    patch_handle_t cls = (patch_handle_t) il2cpp_object_get_class(list);
    patch_handle_t f_size = patchlib_type_get_field(cls, "_size");
    int count = 0;
    if (patchlib_is_valid(f_size))
        patchlib_field_get_value(f_size, list, &count);
    patchlib_free(f_size);
    return count;
}

static patch_handle_t extra_find_spawn_tag(tefstd_vector_t *groups, const char *name) {
    if (!name || !*name)
        return PATCH_NULL;
    for (size_t i = 0; i < tefstd_vector_size(groups); ++i) {
        patch_handle_t g = *(patch_handle_t *)tefstd_vector_at(groups, i);
        if (!patchlib_is_valid(g))
            continue;
        patch_handle_t f = patchlib_type_get_field(g, name);
        if (!patchlib_is_valid(f)) {
            patchlib_free(f);
            continue;
        }
        patch_handle_t elem = extra_read_obj(f, PATCH_NULL);
        patchlib_free(f);
        if (patchlib_is_valid(elem))
            return elem;
        patchlib_free(elem);
    }
    return PATCH_NULL;
}

static bool extra_bestiary_populate_prefix(patch_handle_t populator, void **args,
                                     const patch_method_signature_t *sig, void *result) {
    (void) populator; (void) args; (void) result; (void) sig;
    if (tefstd_vector_size(&g_terraria_npc_registry) == 0)
        return false;
    /* 此时原版 AssetInitializer.Load 已完成，扩 TextureAssets.Npc 不会触发磁盘请求；
     * 又在 BestiaryDB Populate 与 UI 快照之前，时机最稳。 */
    terraria_npc_manager_init_static_once();
    terraria_npc_manager_resize();
    terraria_npc_manager_init_texture2d();
    terraria_npc_manager_init_localized_text();
#ifndef __ANDROID__
    extra_populate_content_samples_now();
#endif
    return false;
}

static void extra_bestiary_populate_postfix(patch_handle_t populator, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) populator; (void) result; (void) sig;
    if (!args || !args[0])
        return;
    patch_handle_t db = *(patch_handle_t *) args[0];
    if (!patchlib_is_valid(db))
        return;

#ifdef __ANDROID__
    /* 等原版完成样本枚举，再写入自定义样本并逐个注册图鉴条目。 */
    extra_populate_content_samples_now();
#endif

    patch_handle_t db_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryDatabase");
    patch_handle_t be_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryEntry");
    patch_handle_t prov_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "CommonEnemyUICollectionInfoProvider");
    patch_handle_t flavor_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "FlavorTextBestiaryInfoElement");
    patch_handle_t catch_elem_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "ItemFromCatchingNPCBestiaryInfoElement");
    patch_handle_t pop_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryDatabaseNPCsPopulator");

    patch_handle_t m_find = extra_method(db_cls, "FindEntryByNPCID", 1);
    patch_handle_t m_register = extra_method_by_param_type(db_cls, "Register", 1, 0, "BestiaryEntry");
    patch_handle_t m_info = extra_method(be_cls, "get_Info", 0);
    patch_handle_t f_ui_provider = extra_field(be_cls, "UIInfoProvider");
    patch_handle_t f_entries = extra_field(db_cls, "_entries");
    patch_handle_t f_by_id = extra_field(db_cls, "_byNpcId");
    patch_handle_t m_enemy = extra_method(be_cls, "Enemy", 1);
    patch_handle_t m_critter = extra_method(be_cls, "Critter", 1);
    patch_handle_t m_town = extra_method(be_cls, "TownNPC", 1);
    patch_handle_t ctor_prov = extra_method(prov_cls, ".ctor", 2);
    patch_handle_t ctor_flavor = extra_method(flavor_cls, ".ctor", 1);
    patch_handle_t ctor_catch = extra_method(catch_elem_cls, ".ctor", 1);

    patch_handle_t entries_list = extra_read_obj(f_entries, db);
    patch_handle_t by_id = extra_read_obj(f_by_id, db);

    tefstd_vector_t groups;
    tefstd_vector_init(&groups, sizeof(patch_handle_t));
    patch_handle_t common_tags = pop_cls ? patchlib_type_get_inner_type(pop_cls, "CommonTags")
                                         : PATCH_NULL;
    patch_handle_t spawn_cond = common_tags
            ? patchlib_type_get_inner_type(common_tags, "SpawnConditions") : PATCH_NULL;
    static const char *group_names[5] = {"Biomes", "Times", "Events", "Invasions", "Visuals"};
    for (int i = 0; i < 5; ++i) {
        patch_handle_t g = spawn_cond
                ? patchlib_type_get_inner_type(spawn_cond, group_names[i]) : PATCH_NULL;
        tefstd_vector_push_back(&groups, &g);
    }

    tefstd_vector_t *registry = terraria_npc_manager_get_npcs();
    int registered = 0;
    for (size_t i = 0; i < tefstd_vector_size(registry); ++i) {
        terraria_npc_handle_t **pp = tefstd_vector_at(registry, i);
        if (!pp || !*pp)
            continue;
        terraria_npc_handle_t *h = *pp;
        int id = h->runtime_id;
        if (id < terraria_npc_id_get_count())
            continue;
        extra_entry_t *e = extra_ensure_entry(h);
        if (!e || !e->credit_id)
            continue;

        /* 清掉自动循环可能已添加的同 id 条目（排除、显式 kind 覆盖或重建时统一处理）。 */
        patch_handle_t existing = PATCH_NULL;
        void *fargs[] = {&id};
        if (patchlib_method_invoke_args(m_find, db, &existing, fargs) &&
            patchlib_is_valid(existing)) {
            patch_handle_t info = PATCH_NULL;
            if (patchlib_method_invoke_args(m_info, existing, &info, NULL) &&
                extra_list_count(info) > 0) {
                patchlib_list_remove(entries_list, &existing);
                patchlib_dictionary_remove(by_id, &id);
            }
            patchlib_free(info);
        }
        patchlib_free(existing);

        if (e->cfg.bestiary_exclude)
            continue;

        int kind = e->cfg.bestiary_kind;
        if (kind < 1 || kind > 3)
            kind = e->auto_kind >= 1 && e->auto_kind <= 3 ? e->auto_kind : 1;
        patch_handle_t factory = kind == 3 ? m_town : (kind == 2 ? m_critter : m_enemy);
        if (!patchlib_is_valid(factory))
            continue;

        patch_handle_t entry_obj = PATCH_NULL;
        void *eargs[] = {&id};
        if (!patchlib_method_invoke_args(factory, PATCH_NULL, &entry_obj, eargs) ||
            !patchlib_is_valid(entry_obj)) {
            patchlib_free(entry_obj);
            continue;
        }
        patch_handle_t info = PATCH_NULL;
        patchlib_method_invoke_args(m_info, entry_obj, &info, NULL);

        if (e->cfg.bestiary_quick_unlock && kind == 1 &&
            patchlib_is_valid(ctor_prov) && patchlib_is_valid(f_ui_provider)) {
            patch_handle_t prov = PATCH_NULL;
            patch_handle_t credit_str = patchlib_string_create(e->credit_id);
            bool quick = true;
            void *pargs[] = {&credit_str, &quick};
            if (credit_str && patchlib_constructor_invoke(ctor_prov, &prov, pargs) && prov)
                patchlib_field_set_value(f_ui_provider, entry_obj, &prov);
            patchlib_free(prov);
            patchlib_free(credit_str);
        }

        if (patchlib_is_valid(info)) {
            for (size_t t = 0; t < e->cfg.bestiary_tag_count; ++t) {
                patch_handle_t tag = extra_find_spawn_tag(&groups, e->cfg.bestiary_tags[t]);
                if (tag) {
                    patchlib_list_add(info, &tag);
                    patchlib_free(tag);
                } else {
                    TEKLOG_DEBUG("npc bestiary: unknown spawn tag %s on %s",
                                e->cfg.bestiary_tags[t], e->npc->internal_name);
                }
            }
            if (e->cfg.bestiary_flavor_text && patchlib_is_valid(ctor_flavor)) {
                char *key = terraria_entity_make_key(TEF_ENTITY(h), "npc_bestiary");
                patch_handle_t key_str = key ? patchlib_string_create(key) : PATCH_NULL;
                free(key);
                patch_handle_t flavor = PATCH_NULL;
                void *fargs_c[] = {&key_str};
                if (key_str && patchlib_constructor_invoke(ctor_flavor, &flavor, fargs_c) &&
                    patchlib_is_valid(flavor))
                    patchlib_list_add(info, &flavor);
                patchlib_free(flavor);
                patchlib_free(key_str);
            }
            if (e->cfg.catch_item > 0 && patchlib_is_valid(ctor_catch)) {
                int item_id = e->cfg.catch_item;
                patch_handle_t elem = PATCH_NULL;
                void *cargs[] = {&item_id};
                if (patchlib_constructor_invoke(ctor_catch, &elem, cargs) &&
                    patchlib_is_valid(elem))
                    patchlib_list_add(info, &elem);
                patchlib_free(elem);
            }
        }
        patchlib_free(info);

        void *rargs[] = {&entry_obj};
        if (patchlib_is_valid(m_register) &&
            patchlib_method_invoke_args(m_register, db, NULL, rargs))
            registered++;
        patchlib_free(entry_obj);
    }

    for (size_t i = 0; i < tefstd_vector_size(&groups); ++i) {
        patch_handle_t g = *(patch_handle_t *)tefstd_vector_at(&groups, i);
        patchlib_free(g);
    }
    tefstd_vector_destroy(&groups);
    patchlib_free(common_tags);
    patchlib_free(spawn_cond);
    patchlib_free(pop_cls);
    patchlib_free(db_cls);
    patchlib_free(be_cls);
    patchlib_free(prov_cls);
    patchlib_free(flavor_cls);
    patchlib_free(catch_elem_cls);
    patchlib_free(by_id);
    patchlib_free(entries_list);
    TEKLOG_DEBUG("npc bestiary: registered %d custom entries into BestiaryDB", registered);
}

static void extra_bestiary_merge_postfix(patch_handle_t db, void **args, void *result,
                                   const patch_method_signature_t *sig) {
    (void) args; (void) result; (void) sig;
    if (!patchlib_is_valid(db))
        return;
    bool any_drops = false;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && !e->cfg.bestiary_exclude && e->cfg.bestiary_drop_count > 0)
            any_drops = true;
    }
    if (!any_drops)
        return;

    patch_handle_t db_cls = patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryDatabase");
    patch_handle_t idb_cls = patchlib_type_get_type(
            "Terraria.GameContent.ItemDropRules", "ItemDropDatabase");
    patch_handle_t drop_cls = patchlib_type_get_type(
            "Terraria.GameContent.ItemDropRules", "CommonDrop");
    patch_handle_t m_extract = extra_method(db_cls, "ExtractDropsForNPC", 2);
    patch_handle_t m_reg = extra_method(idb_cls, "RegisterToNPC", 2);
    patch_handle_t ctor_db = extra_method(idb_cls, ".ctor", 0);
    patch_handle_t ctor_drop = extra_method(drop_cls, ".ctor", 5);
    patch_handle_t temp_db = PATCH_NULL;

    if (patchlib_is_valid(ctor_db) && patchlib_is_valid(ctor_drop) &&
        patchlib_is_valid(m_reg) && patchlib_is_valid(m_extract))
        patchlib_constructor_invoke(ctor_db, &temp_db, NULL);

    if (patchlib_is_valid(temp_db)) {
        for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
            extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
            if (!e || e->cfg.bestiary_exclude || !e->cfg.bestiary_drops ||
                e->cfg.bestiary_drop_count == 0)
                continue;
            int added_rules = 0;
            for (size_t d = 0; d < e->cfg.bestiary_drop_count; ++d) {
                const terraria_npc_drop_info_t *drop = &e->cfg.bestiary_drops[d];
                if (drop->item_id <= 0)
                    continue;
                int item_id = drop->item_id;
                int denom = drop->chance_denominator > 0 ? drop->chance_denominator : 1;
                int min_stack = drop->min_stack > 0 ? drop->min_stack : 1;
                int max_stack = drop->max_stack >= min_stack ? drop->max_stack : min_stack;
                int numer = drop->chance_numerator > 0 ? drop->chance_numerator : 1;
                patch_handle_t rule = PATCH_NULL;
                void *dargs[] = {&item_id, &denom, &min_stack, &max_stack, &numer};
                if (patchlib_constructor_invoke(ctor_drop, &rule, dargs) &&
                    patchlib_is_valid(rule)) {
                    int npc_id = e->npc->runtime_id;
                    void *rargs[] = {&npc_id, &rule};
                    if (patchlib_method_invoke_args(m_reg, temp_db, NULL, rargs))
                        added_rules++;
                    patchlib_free(rule);
                }
            }
            if (added_rules > 0) {
                int npc_id = e->npc->runtime_id;
                void *exargs[] = {&temp_db, &npc_id};
                patchlib_method_invoke_args(m_extract, db, NULL, exargs);
            }
        }
    }
    patchlib_free(temp_db);
    patchlib_free(db_cls);
    patchlib_free(idb_cls);
    patchlib_free(drop_cls);
}

/* ---------------- 智能光标候选与 NPC 描边框 ---------------- */

static void extra_npc_smart_candidate_postfix(patch_handle_t provider, void **args,
                                        void *result, const patch_method_signature_t *sig) {
    (void)sig;
#if defined(__ANDROID__)
    if (!provider || !args || !args[0] || !args[1] || !result)
        return;
#else
    (void)provider;
    (void)result;
    /* 桌面 Hook 的 out 引用写回不可靠，等原版完成查询后再补候选。 */
    if (!args || !args[0] || !extra_f_smart_npc || !extra_f_smart_genuine || !extra_f_smart_x ||
        extra_read_int(extra_f_smart_npc, PATCH_NULL) >= 0 || extra_read_int(extra_f_smart_x, PATCH_NULL) >= 0 ||
        (extra_f_smart_projectile && extra_read_int(extra_f_smart_projectile, PATCH_NULL) >= 0) ||
        (extra_f_smart_potion && extra_read_bool(extra_f_smart_potion, PATCH_NULL)))
        return;
#endif
    float mouse[2];
    patch_handle_t player;
    bool demand_zero;
#if defined(__ANDROID__)
    /* IL2CPP 按值传递此结构体，args[0] 指向字段数据。 */
    typedef struct {
        patch_handle_t player;
        bool demand_zero;
        bool full_interaction;
        float mouse[2];
    } smart_scan_t;
    const smart_scan_t *settings = args[0];
    patch_handle_t *out_slot = *(patch_handle_t **)args[1];
    static patch_handle_t m_reuse = PATCH_NULL;
    if (!out_slot || !settings->full_interaction)
        return;
    player = settings->player;
    demand_zero = settings->demand_zero;
    memcpy(mouse, settings->mouse, sizeof(mouse));
#else
    patch_handle_t settings = *(patch_handle_t *) args[0];
    if (!patchlib_is_valid(settings))
        return;

    static patch_handle_t f_full, f_demand, f_mousevec, f_s_player;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        patch_handle_t st_cls = patchlib_type_get_type(
                "Terraria.GameContent.ObjectInteractions", "SmartInteractScanSettings");
        f_full = extra_field(st_cls, "FullInteraction");
        f_demand = extra_field(st_cls, "DemandOnlyZeroDistanceTargets");
        f_mousevec = extra_field(st_cls, "mousevec");
        f_s_player = extra_field(st_cls, "player");
        patchlib_free(st_cls);
    }
    if (patchlib_is_valid(f_full) && !extra_read_bool(f_full, settings))
        return;

    mouse[0] = mouse[1] = 0.0f;
    if (patchlib_is_valid(f_mousevec))
        patchlib_field_get_value(f_mousevec, settings, mouse);
    player = extra_read_obj(f_s_player, settings);
    demand_zero = extra_read_bool(f_demand, settings);
#endif
    if (!patchlib_is_valid(player))
        return;
    float p_pos[2] = {0.0f, 0.0f};
    int p_w = 0, p_h = 0;
    patchlib_field_get_value(extra_f_pos, player, p_pos);
    patchlib_field_get_value(extra_f_width, player, &p_w);
    patchlib_field_get_value(extra_f_height, player, &p_h);
#if !defined(__ANDROID__)
    patchlib_free(player);
#endif

    const float pcx = p_pos[0] + (float) p_w * 0.5f;
    const float pcy = p_pos[1] + (float) p_h * 0.5f;
    float best_dist = 1.0e30f;
#if defined(__ANDROID__)
    float best_centre = 0.0f;
#endif
    int best_index = -1;

    patch_handle_t npcs = extra_read_obj(extra_f_main_npcs, PATCH_NULL);
    const size_t count = patchlib_array_length(npcs);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t npc = PATCH_NULL;
        if (!patchlib_array_at(npcs, i, &npc) || !patchlib_is_valid(npc)) {
            patchlib_free(npc);
            continue;
        }
        extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(extra_read_int(extra_f_type, npc)));
        if (!e || (!e->cfg.interactable && e->cfg.rescue_to_npc <= 0) ||
            !extra_read_bool(extra_f_active, npc)) {
            patchlib_free(npc);
            continue;
        }
        float np[2] = {0.0f, 0.0f};
        int nw = 0, nh = 0;
        patchlib_field_get_value(extra_f_pos, npc, np);
        patchlib_field_get_value(extra_f_width, npc, &nw);
        patchlib_field_get_value(extra_f_height, npc, &nh);
        const float ncx = np[0] + (float) nw * 0.5f;
        const float ncy = np[1] + (float) nh * 0.5f;
        const float reach_dx = pcx - ncx > 0 ? pcx - ncx : ncx - pcx;
        const float reach_dy = pcy - ncy > 0 ? pcy - ncy : ncy - pcy;
        if (reach_dx > 300.0f || reach_dy > 300.0f) {
            patchlib_free(npc);
            continue;
        }
        const float dx = np[0] > mouse[0] ? np[0] - mouse[0]
                       : (mouse[0] > np[0] + nw ? mouse[0] - (np[0] + nw) : 0.0f);
        const float dy = np[1] > mouse[1] ? np[1] - mouse[1]
                       : (mouse[1] > np[1] + nh ? mouse[1] - (np[1] + nh) : 0.0f);
        const float dist = sqrtf(dx * dx + dy * dy);
        if (demand_zero && dist > 0.0f) {
            patchlib_free(npc);
            continue;
        }
        if (dist < best_dist) {
            best_dist = dist;
            best_index = (int) i;
#if defined(__ANDROID__)
            const float cdx = mouse[0] - ncx, cdy = mouse[1] - ncy;
            best_centre = sqrtf(cdx * cdx + cdy * cdy);
#endif
        }
        patchlib_free(npc);
    }
    patchlib_free(npcs);

    if (best_index < 0)
        return;
#if defined(__ANDROID__)
    if (*(bool *) result && *out_slot) {
        /* 已有原版候选且比我们的更近时保留原版。 */
        static patch_handle_t m_dist_get = PATCH_NULL;
        if (!patchlib_is_valid(m_dist_get)) {
            patch_handle_t cls = (patch_handle_t) il2cpp_object_get_class(*out_slot);
            m_dist_get = extra_method(cls, "get_DistanceFromCursor", 0);
        }
        float vanilla_dist = 0.0f;
        if (patchlib_is_valid(m_dist_get) &&
            patchlib_method_invoke_args(m_dist_get, *out_slot, &vanilla_dist, NULL) &&
            vanilla_dist <= best_dist)
            return;
    }

    if (!patchlib_is_valid(extra_g_smart_cand_obj)) {
        patch_handle_t prov_cls = (patch_handle_t) il2cpp_object_get_class(provider);
        patch_handle_t f_cand = patchlib_type_get_field(prov_cls, "_candidate");
        if (patchlib_is_valid(f_cand)) {
            patchlib_field_get_value(f_cand, provider, &extra_g_smart_cand_obj);
            if (patchlib_is_valid(extra_g_smart_cand_obj))
                extra_keep(extra_g_smart_cand_obj); /* 常驻：写回桌面 out 槽的 GCHandle 必须一直有效 */
            patchlib_free(f_cand);
        }
        patch_handle_t cand_cls = patchlib_is_valid(extra_g_smart_cand_obj)
                ? (patch_handle_t) il2cpp_object_get_class(extra_g_smart_cand_obj) : PATCH_NULL;
        m_reuse = cand_cls ? extra_method(cand_cls, "Reuse", 3) : PATCH_NULL;
    }
    if (!patchlib_is_valid(extra_g_smart_cand_obj) || !patchlib_is_valid(m_reuse))
        return;

    void *rargs[3] = {&best_index, &best_dist, &best_centre};
    if (!patchlib_method_invoke_args(m_reuse, extra_g_smart_cand_obj, NULL, rargs))
        return;
    *out_slot = extra_g_smart_cand_obj;
    *(bool *) result = true;
#else
    bool genuine = true;
    patchlib_field_set_value(extra_f_smart_npc, PATCH_NULL, &best_index);
    patchlib_field_set_value(extra_f_smart_genuine, PATCH_NULL, &genuine);
#endif
}

#ifdef __ANDROID__
static void extra_draw_npcs_outline_postfix(patch_handle_t main_inst, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) main_inst; (void) result; (void) sig;
    if (!extra_s_has_outline || !args || !args[0] || *(const bool *) args[0])
        return; /* 只在非 behindTiles 层画一次 */

    static patch_handle_t g_magic_tex = PATCH_NULL;
    if (!patchlib_is_valid(extra_m_sb_draw))
        return;
    if (!patchlib_is_valid(g_magic_tex) && patchlib_is_valid(extra_f_magic_pixel) &&
        patchlib_is_valid(extra_m_asset_value)) {
        patch_handle_t asset = extra_read_obj(extra_f_magic_pixel, PATCH_NULL);
        if (patchlib_is_valid(asset))
            patchlib_method_invoke_args(extra_m_asset_value, asset, &g_magic_tex, NULL);
        patchlib_free(asset);
        if (patchlib_is_valid(g_magic_tex))
            extra_keep(g_magic_tex);
    }
    patch_handle_t sb = extra_read_obj(extra_f_sprite_batch, PATCH_NULL);
    if (!patchlib_is_valid(sb)) {
        patchlib_free(sb);
        return;
    }
    float screen[2] = {0.0f, 0.0f}, mouse[2] = {0.0f, 0.0f};
    if (patchlib_is_valid(extra_f_screen_pos))
        patchlib_field_get_value(extra_f_screen_pos, PATCH_NULL, screen);
    else if (patchlib_is_valid(extra_m_screen_pos_get))
        patchlib_method_invoke_args(extra_m_screen_pos_get, PATCH_NULL, screen, NULL);
    const bool has_mouse = patchlib_is_valid(extra_m_mouse_world) &&
        patchlib_method_invoke_args(extra_m_mouse_world, PATCH_NULL, mouse, NULL);
    int smart_index = -1;
    bool smart_genuine = false;
    if (patchlib_is_valid(extra_m_smart_genuine) && patchlib_is_valid(extra_m_smart_npc) &&
        patchlib_method_invoke_args(extra_m_smart_genuine, PATCH_NULL, &smart_genuine, NULL) &&
        smart_genuine)
        patchlib_method_invoke_args(extra_m_smart_npc, PATCH_NULL, &smart_index, NULL);
    patch_handle_t npcs = extra_read_obj(extra_f_main_npcs, PATCH_NULL);
    const size_t count = patchlib_array_length(npcs);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t npc = PATCH_NULL;
        if (!patchlib_array_at(npcs, i, &npc) || !patchlib_is_valid(npc) ||
            !extra_read_bool(extra_f_active, npc)) {
            patchlib_free(npc);
            continue;
        }
        extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(extra_read_int(extra_f_type, npc)));
        if (!e || !e->cfg.outline || (patchlib_is_valid(extra_f_hide) && extra_read_bool(extra_f_hide, npc))) {
            patchlib_free(npc);
            continue;
        }
        float np[2] = {0.0f, 0.0f};
        int nw = 0, nh = 0;
        patchlib_field_get_value(extra_f_pos, npc, np);
        patchlib_field_get_value(extra_f_width, npc, &nw);
        patchlib_field_get_value(extra_f_height, npc, &nh);
        const bool hovered = has_mouse &&
                             mouse[0] >= np[0] - 4.0f && mouse[0] <= np[0] + nw + 4.0f &&
                             mouse[1] >= np[1] - 4.0f && mouse[1] <= np[1] + nh + 4.0f;
        const bool selected = smart_index == (int) i;
        if (!e->cfg.outline_always && !hovered && !selected) {
            patchlib_free(npc);
            continue;
        }

        uint8_t alpha = e->cfg.outline_a ? e->cfg.outline_a : 220;
        uint8_t col[4] = {alpha, e->cfg.outline_b, e->cfg.outline_g, e->cfg.outline_r};
        const int x = (int) floorf(np[0] - screen[0]);
        const int y = (int) floorf(np[1] - screen[1]);
        if (e->cfg.get_outline_texture || e->outline_path) {
            if (!e->outline_frames) {
                const int frames = e->npc->frames > 0 ? e->npc->frames : 1;
                e->outline_frames = calloc((size_t)frames, sizeof(*e->outline_frames));
                if (e->outline_frames)
                    e->outline_frame_count = frames;
            }
            int frame[4] = {0};
            if (extra_f_frame)
                patchlib_field_get_value(extra_f_frame, npc, frame);
            const int index = frame[3] > 0 && frame[1] >= 0 ? frame[1] / frame[3] : 0;
            if (e->outline_frames && index < e->outline_frame_count) {
                outline_frame_t *outline = &e->outline_frames[index];
                if (!outline->tried && extra_m_asset_value) {
                    outline->tried = true;
                    patch_handle_t asset = e->outline_path
                        ? terraria_asset_load_png_frames(e->outline_path, index, e->npc->frames > 0 ? e->npc->frames : 1, 1)
                        : e->cfg.get_outline_texture(e->npc, index);
                    if (asset)
                        patchlib_method_invoke_args(extra_m_asset_value, asset, &outline->texture, NULL);
                    patchlib_free(asset);
#ifdef __ANDROID__
                    if (outline->texture)
                        outline->root = patchlib_object_root(outline->texture);
#endif
                }
                if (outline->texture) {
                    const int w = frame[2] > 0 ? frame[2] : nw;
                    const int h = frame[3] > 0 ? frame[3] : nh;
                    int rect[] = {x + (nw - w) / 2, y + nh - h, w, h};
                    void *draw[] = {&outline->texture, rect, col};
                    patchlib_method_invoke_args(extra_m_sb_draw, sb, NULL, draw);
                }
            }
            patchlib_free(npc);
            continue;
        }
        const int bars[4][4] = {
            {x - 2, y - 2, nw + 4, 2}, {x - 2, y + nh, nw + 4, 2},
            {x - 2, y, 2, nh}, {x + nw, y, 2, nh},
        };
        for (int b = 0; g_magic_tex && b < 4; ++b) {
            int rect[4] = {bars[b][0], bars[b][1], bars[b][2], bars[b][3]};
            void *dargs[3] = {&g_magic_tex, rect, col};
            patchlib_method_invoke_args(extra_m_sb_draw, sb, NULL, dargs);
        }
        patchlib_free(npc);
    }
    patchlib_free(npcs);
    patchlib_free(sb);
}
#endif

static void extra_load_rescued_from_companion(void) {
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e)
            e->rescued = false;
    }
    char *base = tef_world_save_base_path();
    if (!base || !base[0]) {
        free(base);
        return;
    }
    char path[1400];
    tef_save_file_t f = {0};
    bool opened = tef_save_make_path(base, path, sizeof(path)) &&
                  tef_save_file_open(path, &f);
    free(base);
    if (!opened)
        return;
    if (f.kind == TEF_SAVE_KIND_WORLD) {
        for (int i = 0; i < f.seg_count; ++i) {
            if (f.segs[i].id != TEF_SAVE_SEG_NPCS)
                continue;
            tef_save_rd_t rd = tef_save_file_seg(&f, i), scan = rd;
            tef_save_tlv_t t;
            while (tef_save_rd_next(&scan, &t)) {
                tef_save_rd_t elems;
                uint32_t count;
                if (t.tag != RESCUE_ARRAY || !tef_save_rd_array_begin(&t, &elems, &count))
                    continue;
                while (count-- && tef_save_rd_next(&elems, &t)) {
                    tef_save_rd_t fields;
                    if (t.type != TEF_SAVE_T_OBJECT || !tef_save_rd_enter(&t, &fields))
                        continue;
                    const char *loader = NULL, *mod = NULL, *name = NULL;
                    tef_save_tlv_t fv;
                    while (tef_save_rd_next(&fields, &fv)) {
                        if (fv.type != TEF_SAVE_T_STR || fv.vlen < 2)
                            continue;
                        if (fv.tag == RESCUE_LOADER) loader = tef_save_rd_str(&fv);
                        else if (fv.tag == RESCUE_MOD) mod = tef_save_rd_str(&fv);
                        else if (fv.tag == RESCUE_NAME) name = tef_save_rd_str(&fv);
                    }
                    if (!loader || !mod || !name)
                        continue;
                    extra_entry_t *e = extra_find_entry(
                            terraria_npc_manager_find_npc(loader, mod, name));
                    if (e && e->cfg.rescue_to_npc > 0)
                        e->rescued = true;
                }
            }
        }
    }
    tef_save_file_close(&f);
}

static void extra_load_chests_postfix(patch_handle_t self, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void) self; (void) args; (void) result; (void) sig;
    extra_load_rescued_from_companion();
}

static void extra_clear_world_postfix(patch_handle_t self, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void) self; (void) args; (void) result; (void) sig;
    extra_s_rescue_chat_entry = NULL;
    extra_s_rescue_chat_slot = -1;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e)
            e->rescued = false;
    }
}

void npc_extra_write_rescued_seg(tef_save_wbuf_t *seg) {
    if (!seg)
        return;
    const size_t arr = tef_save_wb_begin_array(seg, RESCUE_ARRAY);
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        const extra_entry_t *e = *(const extra_entry_t *const *) tefstd_vector_at(&extra_g_entries, i);
        if (!e || e->cfg.rescue_to_npc <= 0 || !e->rescued)
            continue;
        const terraria_npc_handle_t *h = e->npc;
        const size_t elem = tef_save_wb_begin_elem(seg);
        tef_save_wb_tlv_str(seg, RESCUE_LOADER, h->parent_modloader_id);
        tef_save_wb_tlv_str(seg, RESCUE_MOD, h->parent_id);
        tef_save_wb_tlv_str(seg, RESCUE_NAME, h->internal_name);
        tef_save_wb_end(seg, elem);
    }
    tef_save_wb_end_array(seg, arr);
}

static int extra_town_name_culture(void) {
    patch_handle_t manager = extra_read_obj(extra_f_language_instance, PATCH_NULL);
    patch_handle_t culture = PATCH_NULL;
    if (manager && extra_m_active_culture)
        patchlib_method_invoke_args(extra_m_active_culture, manager, &culture, NULL);
    const int id = extra_read_int(extra_f_culture_id, culture);
    patchlib_free(culture);
    patchlib_free(manager);
    return id;
}

static const terraria_npc_name_pool_t *extra_town_name_pool(const extra_entry_t *entry) {
    const size_t count = entry->cfg.town_name_pool_count;
    if (!count)
        return NULL;
    const terraria_npc_name_pool_t *pools = entry->cfg.town_name_pools;
    if (count == 1 && pools[0].culture == 0)
        return &pools[0];

    const int culture = extra_town_name_culture();
    const terraria_npc_name_pool_t *english = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (pools[i].culture == culture)
            return &pools[i];
        if (pools[i].culture == LANGUAGE_ENGLISH)
            english = &pools[i];
    }
    return english;
}

/* 原版在生成及救援后分配名字，并负责后续存档和同步。 */
static void extra_town_name_postfix(patch_handle_t instance, void **args, void *result,
                              const patch_method_signature_t *sig) {
    (void)instance;
    (void)result;
    (void)sig;
    if (extra_net_mode() == 1 || !args || !args[0] || !args[1] || !extra_f_given_name || !extra_m_random_next)
        return;
    extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(*(int *)args[0]));
    const terraria_npc_name_pool_t *pool = e ? extra_town_name_pool(e) : NULL;
    if (!pool || !pool->count)
        return;

    const int slot = *(int *)args[1];
    patch_handle_t npcs = extra_static_array(extra_f_main_npcs);
    patch_handle_t npc = PATCH_NULL;
    if (npcs && slot >= 0 && (size_t)slot < patchlib_array_length(npcs))
        patchlib_array_at(npcs, (size_t)slot, &npc);
    if (npc && extra_read_bool(extra_f_town, npc)) {
        int count = (int)pool->count, index = 0;
        void *random_args[] = {&count};
        patch_handle_t random = extra_read_obj(extra_f_world_random, PATCH_NULL);
        if (random && patchlib_method_invoke_args(extra_m_random_next, random, &index, random_args) &&
            index >= 0 && index < count) {
            patch_handle_t name = patchlib_string_create(pool->names[index]);
            if (name) {
                patchlib_field_set_value(extra_f_given_name, npc, &name);
                if (extra_f_unique_info) {
                    bool dirty = true;
                    patchlib_field_set_value(extra_f_unique_info, npc, &dirty);
                }
                patchlib_free(name);
            }
        }
        patchlib_free(random);
    }
    patchlib_free(npc);
    patchlib_free(npcs);
}

/* DrawNPCDirect 在双端都使用同一个按类型索引的贴图表。 */
static bool extra_town_texture_prefix(patch_handle_t instance, void **args,
                                const patch_method_signature_t *sig, void *result) {
    (void)instance;
    (void)sig;
    (void)result;
    if (!extra_s_has_shimmer_texture || !args || !args[1] || !extra_f_variation)
        return false;
    patch_handle_t npc = *(patch_handle_t *)args[1];
    const int type = extra_read_int(extra_f_type, npc);
    extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(type));
    if (!e || !e->cfg.get_shimmer_texture)
        return false;

    const bool shimmer = extra_read_int(extra_f_variation, npc) == 1;
    if (!shimmer)
        return false;
    patch_handle_t textures = extra_static_array(extra_f_npc_textures);
    if (textures && (size_t)type < patchlib_array_length(textures)) {
        if (!e->shimmer_texture_tried) {
            if (!patchlib_array_at(textures, (size_t)type, &e->normal_texture) ||
                !patchlib_is_valid(e->normal_texture)) {
                patchlib_free(textures);
                return false;
            }
            e->shimmer_texture_tried = true;
            e->shimmer_texture = e->cfg.get_shimmer_texture(e->npc);
#ifdef __ANDROID__
            e->normal_root = patchlib_object_root(e->normal_texture);
            e->shimmer_root = patchlib_object_root(e->shimmer_texture);
#endif
        }
        if (e->shimmer_texture)
            patchlib_array_set(textures, (size_t)type, &e->shimmer_texture);
    }
    patchlib_free(textures);
    return false;
}

/* 贴图表按类型共享，只在当前微光居民的绘制期间替换。 */
static void extra_town_texture_postfix(patch_handle_t instance, void **args, void *result,
                                 const patch_method_signature_t *sig) {
    (void)instance;
    (void)result;
    (void)sig;
    if (!extra_s_has_shimmer_texture || !args || !args[1] || !extra_f_variation)
        return;
    patch_handle_t npc = *(patch_handle_t *)args[1];
    if (extra_read_int(extra_f_variation, npc) != 1)
        return;

    const int type = extra_read_int(extra_f_type, npc);
    extra_entry_t *e = extra_find_entry(terraria_npc_manager_get_npc(type));
    if (!e || !e->normal_texture || !e->shimmer_texture)
        return;

    patch_handle_t textures = extra_static_array(extra_f_npc_textures);
    if (textures && (size_t)type < patchlib_array_length(textures))
        patchlib_array_set(textures, (size_t)type, &e->normal_texture);
    patchlib_free(textures);
}

static void extra_free_town_textures(extra_entry_t *e) {
    for (int i = 0; i < e->outline_frame_count; ++i) {
#ifdef __ANDROID__
        patchlib_object_unroot(e->outline_frames[i].root);
#endif
        patchlib_free(e->outline_frames[i].texture);
    }
    free(e->outline_frames);
#ifdef __ANDROID__
    patchlib_object_unroot(e->normal_root);
    patchlib_object_unroot(e->shimmer_root);
#endif
    patchlib_free(e->normal_texture);
    patchlib_free(e->shimmer_texture);
}

bool terraria_npc_manager_configure_extra(terraria_npc_handle_t *npc,
        const terraria_npc_extra_config_t *config) {
    if (!npc || !config || config->town_name_pool_count > LANGUAGE_CHINESE_TRADITIONAL + 1 ||
        (config->town_name_pool_count && !config->town_name_pools))
        return false;
    for (size_t i = 0; i < config->town_name_pool_count; ++i) {
        const terraria_npc_name_pool_t *pool = &config->town_name_pools[i];
        if (pool->culture < 0 || pool->culture > LANGUAGE_CHINESE_TRADITIONAL ||
            pool->count > 256 || (pool->count && !pool->names))
            return false;
        for (size_t j = 0; j < pool->count; ++j)
            if (!pool->names[j] || !*pool->names[j])
                return false;
    }
    if (config->bestiary_tag_count > 0 && !config->bestiary_tags)
        return false;
    if (config->bestiary_drop_count > 0 && !config->bestiary_drops)
        return false;
    if (config->bestiary_tag_count > 64 || config->bestiary_drop_count > 256)
        return false;
    extra_entry_t *e = extra_ensure_entry(npc);
    if (!e)
        return false;
    char *outline = config->outline_texture_path ? strdup(config->outline_texture_path) : NULL;
    if (config->outline_texture_path && !outline) return false;
    free(e->outline_path);
    e->outline_path = outline;
    e->cfg = *config;
    e->cfg.outline_texture_path = e->outline_path;
    if (e->cfg.shimmer_to_item < 0)
        e->cfg.shimmer_to_item = -1;
#ifdef __ANDROID__
    if (e->cfg.outline)
        extra_s_has_outline = true;
#endif

    if (e->cfg.get_shimmer_texture)
        extra_s_has_shimmer_texture = true;
    extra_sync_extra_sets(e);
    extra_sync_banners();
    return true;
}

bool terraria_npc_manager_configure_named_extra(terraria_npc_handle_t *npc,
        const terraria_npc_extra_config_t *config, const terraria_npc_extra_refs_t *refs) {
    if (!npc || !config || !refs) return false;
    terraria_npc_extra_config_t resolved = *config;
    if (refs->catch_item) {
        int id = terraria_content_resolve(TERRARIA_CONTENT_ITEM, refs->catch_item);
        resolved.catch_item = id > 0 ? id : 0;
    }
    if (refs->shimmer_npc)
        resolved.shimmer_to_npc = terraria_content_resolve(TERRARIA_CONTENT_NPC, refs->shimmer_npc);
    if (refs->shimmer_item)
        resolved.shimmer_to_item = terraria_content_resolve(TERRARIA_CONTENT_ITEM, refs->shimmer_item);
    if (refs->banner_item) {
        int id = terraria_content_resolve(TERRARIA_CONTENT_ITEM, refs->banner_item);
        resolved.banner_item = id > 0 ? id : 0;
    }
    if (refs->rescue_npc) {
        int id = terraria_content_resolve(TERRARIA_CONTENT_NPC, refs->rescue_npc);
        resolved.rescue_to_npc = id > 0 ? id : 0;
    }
    npc_loot_entry_t *loot = named_loot;
    while (loot && loot->npc != npc) loot = loot->next;
    terraria_npc_drop_info_t *drops = loot && loot->count
            ? calloc(loot->count, sizeof(*drops)) : NULL;
    if (loot && loot->count && !drops) return false;
    size_t count = 0;
    if (loot) for (size_t i = 0; i < loot->count; ++i) {
        const terraria_npc_loot_t *rule = &loot->rules[i];
        int id = rule->item_name ? terraria_content_resolve(TERRARIA_CONTENT_ITEM, rule->item_name)
                                 : rule->item_id;
        if (id > 0) drops[count++] = (terraria_npc_drop_info_t){
            id, rule->chance_numerator, rule->chance_denominator, rule->min_stack, rule->max_stack};
    }
    resolved.bestiary_drops = drops;
    resolved.bestiary_drop_count = count;
    if (!terraria_npc_manager_configure_extra(npc, &resolved)) {
        free(drops);
        return false;
    }
    extra_entry_t *entry = extra_find_entry(npc);
    free(entry->resolved_drops);
    entry->resolved_drops = drops;
    return true;
}

void npc_extra_forget(terraria_npc_handle_t *npc) {
    if (extra_s_rescue_chat_entry && extra_s_rescue_chat_entry->npc == npc) {
        extra_s_rescue_chat_entry = NULL;
        extra_s_rescue_chat_slot = -1;
    }
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e && e->npc == npc) {
            extra_free_town_textures(e);
            free(e->resolved_drops);
            free(e->outline_path);
            free(e->credit_id);
            free(e);
            tefstd_vector_erase(&extra_g_entries, i, NULL);
            break;
        }
    }
}

void npc_extra_init(void) {
    if (extra_g_initialized)
        return;
    extra_g_initialized = true;
    tefstd_vector_init(&extra_g_entries, sizeof(extra_entry_t *));
    tefstd_vector_init(&extra_g_handles, sizeof(patch_handle_t));
    tefstd_vector_init(&extra_g_hooks, sizeof(patch_hook_id_t));
    extra_s_samples_ready = false;

    extra_npc_cls = extra_keep(patchlib_type_get_type("Terraria", "NPC"));
    patch_handle_t main_cls = extra_keep(patchlib_type_get_type("Terraria", "Main"));
    patch_handle_t player_cls = extra_keep(patchlib_type_get_type("Terraria", "Player"));
    patch_handle_t item_cls = extra_keep(patchlib_type_get_type("Terraria", "Item"));

    extra_f_type = extra_field(extra_npc_cls, "type");
    extra_f_active = extra_field(extra_npc_cls, "active");
    extra_f_town = extra_field(extra_npc_cls, "townNPC");
    extra_f_ai_style = extra_field(extra_npc_cls, "aiStyle");
    extra_f_friendly = extra_field(extra_npc_cls, "friendly");
    extra_f_homeless = extra_field(extra_npc_cls, "homeless");
    extra_f_damage = extra_field(extra_npc_cls, "damage");
    extra_f_def_damage = extra_field(extra_npc_cls, "defDamage");
    extra_f_net_update = extra_field(extra_npc_cls, "netUpdate");
    extra_f_catch_item = extra_field(extra_npc_cls, "catchItem");
    extra_f_catch_counter = extra_field(extra_npc_cls, "catchableNPCTempImmunityCounter");
    extra_f_release_owner = extra_field(extra_npc_cls, "releaseOwner");
    extra_f_pos = extra_field(extra_npc_cls, "position");
    extra_f_width = extra_field(extra_npc_cls, "width");
    extra_f_height = extra_field(extra_npc_cls, "height");
    extra_f_who = extra_field(extra_npc_cls, "whoAmI");
    extra_f_life_max = extra_field(extra_npc_cls, "lifeMax");

    extra_f_player_who = extra_field(player_cls, "whoAmI");
    extra_f_player_active = extra_field(player_cls, "active");
    extra_f_player_talk = extra_field(player_cls, "talkNPC");
    extra_f_main_npcs = extra_field(main_cls, "npc");
    extra_f_main_players = extra_field(main_cls, "player");
    extra_f_net_mode = extra_field(main_cls, "netMode");
    extra_f_npc_catchable = extra_field(main_cls, "npcCatchable");
#ifdef __ANDROID__
    extra_m_smart_npc = extra_method(main_cls, "get_SmartInteractNPC", 0);
    extra_m_smart_genuine = extra_method(main_cls, "get_SmartInteractShowingGenuine", 0);
    extra_f_hide = extra_field(extra_npc_cls, "hide");
    extra_f_frame = extra_field(extra_npc_cls, "frame");
    extra_f_screen_pos = extra_field(main_cls, "screenPosition");
    extra_f_sprite_batch = extra_field(main_cls, "spriteBatch");
    patch_handle_t sp_prop = patchlib_type_get_property(main_cls, "screenPosition");
    if (patchlib_is_valid(sp_prop)) {
        extra_m_screen_pos_get = extra_keep(patchlib_property_get_get_method(sp_prop));
        patchlib_free(sp_prop);
    }
    extra_m_mouse_world = extra_method(main_cls, "get_MouseWorld", 0);
#else
    extra_f_smart_npc = extra_field(main_cls, "SmartInteractNPC");
    extra_f_smart_genuine = extra_field(main_cls, "SmartInteractShowingGenuine");
#endif

    extra_m_can_release = extra_method(extra_npc_cls, "CanReleaseNPCs", 1);
    extra_f_my_player = extra_field(main_cls, "myPlayer");
    extra_m_get_my_player = extra_method(main_cls, "get_myPlayer", 0);
    extra_f_chat_text = extra_field(main_cls, "npcChatText");
    extra_m_set_chat_text = extra_method(main_cls, "set_npcChatText", 1);
    extra_m_get_chat = extra_method(extra_npc_cls, "GetChat", 0);
    extra_m_transform_bound = extra_method(extra_npc_cls, "AI_000_TransformBoundNPC", 2);
    extra_m_captured_item = extra_method(item_cls, "DefaultToCapturedCritter", 1);
    extra_f_captured_create_tile = extra_field(item_cls, "createTile");

    patch_handle_t npc_ids = extra_keep(patchlib_type_get_type("Terraria.ID", "NPCID"));
    patch_handle_t sets = npc_ids ? patchlib_type_get_inner_type(npc_ids, "Sets") : PATCH_NULL;
    if (patchlib_is_valid(sets)) {
        extra_f_shimmer_town = extra_field(sets, "ShimmerTownTransform");
        extra_f_shimmer_npc = extra_field(sets, "ShimmerTransformToNPC");
        extra_f_shimmer_item = extra_field(sets, "ShimmerTransformToItem");
        extra_f_bound_town = extra_field(sets, "BoundTownNPCs");
        patchlib_free(sets);
    }
    extra_f_npc_search = extra_field(npc_ids, "Search");

    patch_handle_t item_ids = extra_keep(patchlib_type_get_type("Terraria.ID", "ItemID"));
    patch_handle_t item_sets = item_ids ? patchlib_type_get_inner_type(item_ids, "Sets") : PATCH_NULL;
    if (patchlib_is_valid(item_sets)) {
        extra_f_kills_to_banner = extra_field(item_sets, "KillsToBanner");
        patchlib_free(item_sets);
    }

    extra_f_bestiary_tracker = extra_field(main_cls, "BestiaryTracker");
    if (patchlib_is_valid(extra_f_bestiary_tracker)) {
        patch_handle_t tracker_type = patchlib_field_get_type_handle(extra_f_bestiary_tracker);
        if (patchlib_is_valid(tracker_type)) {
            extra_f_kills_tracker = extra_field(tracker_type, "Kills");
            if (patchlib_is_valid(extra_f_kills_tracker)) {
                patch_handle_t kills_type = patchlib_field_get_type_handle(extra_f_kills_tracker);
                extra_m_register_kill = extra_method(kills_type, "RegisterKill", 1);
                patchlib_free(kills_type);
            }
        }
        patchlib_free(tracker_type);
    }

#ifdef __ANDROID__
    patch_handle_t tex_assets = extra_keep(patchlib_type_get_type("Terraria.GameContent", "TextureAssets"));
    extra_f_magic_pixel = extra_field(tex_assets, "MagicPixel");
    if (patchlib_is_valid(extra_f_magic_pixel)) {
        patch_handle_t at = patchlib_field_get_type_handle(extra_f_magic_pixel);
        extra_m_asset_value = extra_method(at, "get_Value", 0);
        patchlib_free(at);
    }
    patch_handle_t sb_cls = extra_keep(patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "SpriteBatch"));
    extra_m_sb_draw = extra_method_by_param_type(sb_cls, "Draw", 3, 1, "Rectangle");
#endif

    patch_handle_t pop_cls = extra_keep(patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryDatabaseNPCsPopulator"));
    extra_add_hook(extra_method(pop_cls, "Populate", 1), extra_bestiary_populate_prefix, extra_bestiary_populate_postfix);

    patch_handle_t db_cls = patchlib_type_get_type("Terraria.GameContent.Bestiary", "BestiaryDatabase");
    extra_add_hook(extra_method(db_cls, "Merge", 1), NULL, extra_bestiary_merge_postfix);
    patchlib_free(db_cls);

    extra_add_hook(extra_method(item_cls, "SetDefaults", 2), NULL, extra_item_set_defaults_postfix);
    extra_add_hook(extra_method(extra_npc_cls, "ReleaseNPC", 5), extra_release_npc_prefix, NULL);
#if defined(__ANDROID__)
    extra_add_hook(extra_method(extra_npc_cls, "NPCLoot", 0), NULL, extra_loot_postfix);
#endif

    patch_handle_t bs = patchlib_type_get_type("Terraria.GameContent", "BannerSystem");
    extra_add_hook(extra_method(bs, "NPCtoBanner", 1), extra_npc_to_banner_prefix, NULL);
    extra_add_hook(extra_method(bs, "BannerToItem", 1), extra_banner_to_item_prefix, NULL);
    extra_add_hook(extra_method(bs, "BannerToNPC", 1), extra_banner_to_npc_prefix, NULL);
    patchlib_free(bs);

#if defined(__ANDROID__)
    patch_handle_t prov_cls = patchlib_type_get_type(
            "Terraria.GameContent.ObjectInteractions", "NPCSmartInteractCandidateProvider");
    extra_add_hook(extra_method(prov_cls, "ProvideCandidate", 2), NULL, extra_npc_smart_candidate_postfix);
    patchlib_free(prov_cls);
#else
    extra_f_smart_x = extra_field(main_cls, "SmartInteractX");
    extra_f_smart_projectile = extra_field(main_cls, "SmartInteractProj");
    extra_f_smart_potion = extra_field(main_cls, "SmartInteractPotionOfReturn");
    patch_handle_t smart = extra_keep(patchlib_type_get_type(
            "Terraria.GameContent.ObjectInteractions", "SmartInteractSystem"));
    extra_add_hook(extra_method(smart, "RunQuery", 1), NULL, extra_npc_smart_candidate_postfix);
#endif

    extra_f_variation = extra_field(extra_npc_cls, "townNpcVariationIndex");
    patch_handle_t language = extra_keep(patchlib_type_get_type("Terraria.Localization", "LanguageManager"));
    patch_handle_t culture = extra_keep(patchlib_type_get_type("Terraria.Localization", "GameCulture"));
    extra_f_language_instance = extra_field(language, "Instance");
    extra_m_active_culture = extra_method(language, "get_ActiveCulture", 0);
    extra_f_culture_id = extra_field(culture, "LegacyId");
    extra_f_given_name = extra_field(extra_npc_cls, "_givenName");
    extra_f_unique_info = extra_field(extra_npc_cls, "needsUniqueInfoUpdate");
    extra_f_npc_textures = extra_field(extra_keep(patchlib_type_get_type("Terraria.GameContent", "TextureAssets")), "Npc");
    extra_f_world_random = extra_field(main_cls, "rand");
    extra_m_random_next = extra_method(extra_keep(patchlib_type_get_type("Terraria.Utilities", "UnifiedRandom")), "Next", 1);

    patch_handle_t world_gen = patchlib_type_get_type("Terraria", "WorldGen");
    extra_add_hook(extra_method(world_gen, "clearWorld", 0), NULL, extra_clear_world_postfix);
    patchlib_free(world_gen);

    patch_handle_t world_file = patchlib_type_get_type("Terraria.IO", "WorldFile");
    extra_add_hook(extra_method(world_file, "LoadChests", 1), NULL, extra_load_chests_postfix);
    patchlib_free(world_file);

    TEKLOG_DEBUG("npc extra: initialized hooks for capture/shimmer/rescue/bestiary/banner/interact");
}

void npc_extra_install_world_hooks(void) {
    if (!extra_g_initialized || extra_s_world_hooks_installed)
        return;
    extra_s_world_hooks_installed = true;

    /* Mono 安装钩子时会编译原方法，可能提前初始化居民外观表。
     * 等 Main.Initialize 完成，确保 LegacyNPCProfile 能使用 Main.Assets。 */
    patch_handle_t main_cls = extra_keep(patchlib_type_get_type("Terraria", "Main"));
    patch_handle_t player_cls = extra_keep(patchlib_type_get_type("Terraria", "Player"));
    extra_m_set_talk = extra_method(player_cls, "SetTalkNPC", 1);
    extra_add_hook(extra_m_set_talk, NULL, extra_rescue_talk_postfix);
    extra_add_hook(extra_method(extra_npc_cls, "GiveTownUniqueDataToNPCsThatNeedIt", 2), NULL, extra_town_name_postfix);
    extra_add_hook(extra_method(main_cls, "DrawNPCDirect", 4), extra_town_texture_prefix, extra_town_texture_postfix);
#if defined(__ANDROID__)
    extra_add_hook(extra_method(main_cls, "DrawNPCDirect", 6), extra_town_texture_prefix, extra_town_texture_postfix);
    extra_add_hook(extra_method(main_cls, "DrawNPCs", 1), NULL, extra_draw_npcs_outline_postfix);
#endif
}

void npc_extra_destroy(void) {
    extra_s_rescue_chat_entry = NULL;
    extra_s_rescue_chat_slot = -1;
    if (!extra_g_initialized)
        return;
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_hooks); ++i)
        patchlib_uninstall_hook(*(patch_hook_id_t *)tefstd_vector_at(&extra_g_hooks, i));
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&extra_g_entries, i);
        if (e) {
            extra_free_town_textures(e);
            free(e->resolved_drops);
            free(e->outline_path);
            free(e->credit_id);
            free(e);
        }
    }
    for (size_t i = 0; i < tefstd_vector_size(&extra_g_handles); ++i)
        patchlib_free(*(patch_handle_t *)tefstd_vector_at(&extra_g_handles, i));
    tefstd_vector_destroy(&extra_g_hooks);
    tefstd_vector_destroy(&extra_g_handles);
    tefstd_vector_destroy(&extra_g_entries);
    extra_g_initialized = false;
    extra_m_set_talk = PATCH_NULL;
    extra_s_world_hooks_installed = false;
#ifdef __ANDROID__
    extra_s_has_outline = false;
#endif
    extra_s_has_shimmer_texture = false;
    extra_s_samples_ready = false;
    extra_s_banner_base_ready = false;
#if defined(__ANDROID__)
    extra_g_smart_cand_obj = PATCH_NULL;
#endif
}
