/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_MOD_CONTENT_H
#define TEFKERNEL_MOD_CONTENT_H

#include "../core/control.h"
#include "item_manager.h"
#include "npc_manager.h"
#include "projectile_manager.h"
#include "buff_manager.h"
#include "tile_manager.h"
#include "prefix_manager.h"
#include "content_defaults.h"
#include "language_manager.h"
#include "../asset.h"
#include "audio_manager.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define TERRARIA_MOD_IDENTITY \
    const char *name, *texture; \
    const char *resource_directory; \
    const char *name_zh, *name_en, *description_zh, *description_en

/* 零值默认不覆盖游戏字段；需要写入零时，在 zero_fields 中指定字段名。 */
typedef struct {
    const char *const *names;
    size_t count;
} terraria_mod_zero_fields_t;

typedef struct {
    /* 物品须在文件作用域声明，建议加 static。下列两个字段由注册接口维护。 */
    terraria_item_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    const char *display_name;
    int damage, crit, useTime, useAnimation, useStyle, maxStack, mana, rare;
    bool autoReuse, noMelee, consumable, accessory;
    float knockBack, shootSpeed;
    const char *shoot;       /* 弹幕完整名称 */
    const char *create_tile; /* 图格完整名称 */
    const char *use_sound;   /* 原版音效名 */
    terraria_audio_t *use_audio;
    int shoot_id, create_tile_id;
    int prefix_class, sacrifice_count;
    const char *equipment_slot, *equipment_texture;
    int equipment_index, equipment_frames;
    terraria_mod_zero_fields_t zero_fields;
    void (*set_defaults)(terraria_item_handle_t *, patch_handle_t);
    void (*use)(terraria_item_handle_t *, patch_handle_t, patch_handle_t);
    bool (*can_use)(terraria_item_handle_t *, patch_handle_t, patch_handle_t, bool);
    terraria_equip_effect_fn hold, update_inventory, update_accessory;
    terraria_item_shoot_fn shoot_callback;
    terraria_item_shoot_stats_fn modify_shoot_stats;
    terraria_item_consume_fn consume;
    terraria_item_pickup_fn can_pickup;
    terraria_item_stack_fn can_stack;
    terraria_item_bag_fn open_bag;
    terraria_item_tooltip_fn tooltip;
    const char *shimmer_target;
    const terraria_item_events_t *events;
} terraria_mod_item_t;

typedef struct {
    terraria_projectile_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    int width, height, damage, timeLeft, penetrate, aiStyle, frames;
    bool friendly, hostile, tileCollide, vanilla_ai, no_ai;
    float knockBack;
    const char *kill_sound;
    terraria_audio_t *kill_audio;
    terraria_mod_zero_fields_t zero_fields;
    void (*set_defaults)(terraria_projectile_handle_t *, patch_handle_t);
    void (*ai)(terraria_projectile_handle_t *, patch_handle_t);
    void (*on_kill)(terraria_projectile_handle_t *, patch_handle_t);
    void (*on_hit_npc)(terraria_projectile_handle_t *, patch_handle_t, patch_handle_t, int, int, bool);
    void (*on_hit_player)(terraria_projectile_handle_t *, patch_handle_t, patch_handle_t, int, int, bool, bool);
    void (*on_tile_collide)(terraria_projectile_handle_t *, patch_handle_t, float, float);
    terraria_projectile_pre_ai_fn pre_ai;
    terraria_projectile_post_ai_fn post_ai;
    bool (*pre_draw)(terraria_projectile_handle_t *, patch_handle_t);
    void (*post_draw)(terraria_projectile_handle_t *, patch_handle_t);
    void (*on_spawn)(terraria_projectile_handle_t *, patch_handle_t);
} terraria_mod_projectile_t;

typedef struct {
    terraria_npc_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    int width, height, lifeMax, damage, defense, aiStyle, frames;
    bool friendly, boss, vanilla_ai;
    float knockBackResist, value;
    const char *hit_sound, *death_sound;
    terraria_audio_t *hit_audio, *death_audio;
    terraria_mod_zero_fields_t zero_fields;
    void (*set_defaults)(terraria_npc_handle_t *, patch_handle_t);
    void (*ai)(terraria_npc_handle_t *, patch_handle_t);
    void (*on_death)(terraria_npc_handle_t *, patch_handle_t);
    bool (*can_spawn)(terraria_npc_handle_t *, patch_handle_t);
    terraria_npc_pre_ai_fn pre_ai;
    terraria_npc_post_ai_fn post_ai;
    terraria_npc_pre_ai_fn pre_draw;
    terraria_npc_post_ai_fn post_draw;
    void (*on_spawn)(terraria_npc_handle_t *, patch_handle_t, patch_handle_t);
    bool town_moods;
    bool auto_facing;
    float spawn_weight;
    uint32_t spawn_time, spawn_depth, spawn_biomes;
    const terraria_npc_town_config_t *town;
    const terraria_npc_extra_config_t *extra;
    const terraria_npc_extra_refs_t *extra_refs;
    const terraria_npc_loot_t *loot;
    size_t loot_count;
    const terraria_npc_named_offer_t *shop;
    size_t shop_count;
    bool (*shop_condition)(terraria_npc_handle_t *, size_t);
} terraria_mod_npc_t;

typedef struct {
    terraria_buff_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    bool debuff, no_time_display, pvp, light_pet, vanity_pet, persist_on_death;
    int priority, reapply_cap, npc_reapply_cap;
    const char *group;
    void (*apply)(terraria_buff_handle_t *, patch_handle_t, int, patch_handle_t);
    void (*update)(terraria_buff_handle_t *, patch_handle_t, int);
    void (*update_npc)(terraria_buff_handle_t *, patch_handle_t, int);
} terraria_mod_buff_t;

typedef struct {
    terraria_tile_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    bool solid, solid_top, merge_dirt, block_light, frame_important;
    bool cut, no_fail, no_attach, table, lava_death, water_death, interactable;
    int min_pick, drop_stack, tile_width, tile_height;
    bool has_map_color;
    unsigned char map_r, map_g, map_b;
    float mine_resist;
    terraria_tile_object_style_t object_style;
    const char *drop_item_name;
    int drop_item_id;
    const char *const *merge_names, *const *adjacent_names;
    size_t merge_count, adjacent_count;
    const int *merge_ids, *adjacent_ids;
    size_t merge_id_count, adjacent_id_count;
    int animation_frames, animation_height, animation_ticks;
    const char *outline_texture;
    bool interaction_animation;
    bool container;
    bool (*on_interact)(terraria_tile_handle_t *, int, int, int);
    bool (*get_drop)(terraria_tile_handle_t *, int, int, int *, int *);
    bool (*get_light)(terraria_tile_handle_t *, int, int, float *, float *, float *);
    void (*on_wire)(terraria_tile_handle_t *, int, int);
    void (*random_update)(terraria_tile_handle_t *, int, int);
    terraria_tile_rule_t can_place, can_kill;
} terraria_mod_tile_t;

typedef struct {
    terraria_prefix_handle_t handle;
    bool registered;

    TERRARIA_MOD_IDENTITY;
    terraria_prefix_category_t category;
    terraria_prefix_ops_t callbacks;
} terraria_mod_prefix_t;
#undef TERRARIA_MOD_IDENTITY

/* 私有目录资源只接受相对路径，子目录使用斜杠。 */
static inline char *terraria_mod_resource_path(const char *directory, const char *path) {
    if (!path || !*path) return NULL;
    if (directory) {
        if (strchr(path, ':') || strchr(path, '\\')) return NULL;
        for (const char *part = path; ;) {
            const char *slash = strchr(part, '/');
            size_t length = slash ? (size_t)(slash - part) : strlen(part);
            if (!length || (length == 2 && part[0] == '.' && part[1] == '.')) return NULL;
            if (!slash) break;
            part = slash + 1;
        }
    }
    size_t size = strlen(path) + (directory ? strlen(directory) + 1 : 0) + 1;
    char *full = (char *)malloc(size);
    if (full) {
        if (directory) snprintf(full, size, "%s/%s", directory, path);
        else memcpy(full, path, size);
    }
    return full;
}

/* 名称在内核分配 ID 后解析，允许引用后注册的内容。 */
static inline void terraria_mod_npc_init_static(terraria_npc_handle_t *handle) {
    terraria_mod_npc_t *mod = (terraria_mod_npc_t *)handle;
    terraria_npc_extra_config_t extra = *mod->extra;
    char *outline = terraria_mod_resource_path(mod->resource_directory, extra.outline_texture_path);
    extra.outline_texture_path = outline;
    if (mod->extra_refs)
        terraria_npc_manager_configure_named_extra(handle, &extra, mod->extra_refs);
    else
        terraria_npc_manager_configure_extra(handle, &extra);
    free(outline);
}

static inline bool terraria_mod_has_zero(terraria_mod_zero_fields_t fields, const char *name) {
    if (!fields.names) return false;
    for (size_t i = 0; i < fields.count; ++i)
        if (!strcmp(fields.names[i], name)) return true;
    return false;
}

static inline bool terraria_mod_number(terraria_content_kind_t kind, void *handle,
        terraria_mod_zero_fields_t zeros, const char *name, patch_type_t type, const void *value, bool nonzero) {
    return (!nonzero && !terraria_mod_has_zero(zeros, name)) ||
           terraria_content_set_default(kind, handle, name, type, value);
}

static inline bool terraria_mod_boolean(terraria_content_kind_t kind, void *handle,
                                       const char *name, bool value) {
    return terraria_content_set_default(kind, handle, name, PATCH_BOOL, &value);
}

static inline bool terraria_mod_text(void *owner, const char *kind, const char *loader,
        const char *mod, const char *name, const char *zh, const char *en,
        const char *desc_zh, const char *desc_en, const char *description_kind) {
    const char *values[] = {zh, en, desc_zh, desc_en};
    const char *categories[] = {kind, kind, description_kind, description_kind};
    const language_culture_t cultures[] = {LANGUAGE_CHINESE_SIMPLIFIED, LANGUAGE_ENGLISH,
        LANGUAGE_CHINESE_SIMPLIFIED, LANGUAGE_ENGLISH};
    for (size_t i = 0; i < 4; ++i) {
        if (!values[i] || !categories[i]) continue;
        size_t size = strlen(categories[i]) + strlen(loader) + strlen(mod) + 3;
        char *category = (char *)malloc(size);
        if (!category) return false;
        snprintf(category, size, "%s_%s_%s", categories[i], loader, mod);
        bool ok = terraria_language_manager_set_text(owner, cultures[i], category, name, values[i]);
        free(category);
        if (!ok) return false;
    }
    return true;
}

#define TERRARIA_MOD_TEXTURE(kind, load) \
    static inline patch_handle_t terraria_mod_##kind##_texture(terraria_##kind##_handle_t *handle) { \
        const terraria_mod_##kind##_t *content = (terraria_mod_##kind##_t *)handle; \
        char *path = terraria_mod_resource_path(content->resource_directory, content->texture); \
        patch_handle_t texture = path ? load(path) : PATCH_NULL; \
        free(path); \
        return texture; \
    }
TERRARIA_MOD_TEXTURE(item, terraria_asset_load_png)
TERRARIA_MOD_TEXTURE(projectile, terraria_asset_load_png)
TERRARIA_MOD_TEXTURE(npc, terraria_asset_load_png)
TERRARIA_MOD_TEXTURE(buff, terraria_texture2d_load_png)
TERRARIA_MOD_TEXTURE(tile, terraria_asset_load_png)
#undef TERRARIA_MOD_TEXTURE

/* 注册失败会清理已登记的属性和文本。 */
#define TERRARIA_MOD_START(kind, ops) \
    if (!mod || mod->registered || !cfg || !scope || !scope->modloader_id || !scope->mod_id || !cfg->name) return false; \
    terraria_##kind##_handle_t *h = &mod->handle; \
    memset(h, 0, sizeof(*h)); \
    h->parent_modloader_id = scope->modloader_id; h->parent_id = scope->mod_id; \
    h->internal_name = cfg->name; h->runtime_id = -1; \
    if (cfg->texture) h->ops.get_texture = terraria_mod_##kind##_texture
#define TERRARIA_MOD_FINISH(kind, content, description) \
    if (!terraria_##kind##_manager_register_##kind(h)) return false; \
    if (!terraria_mod_text(h, content, scope->modloader_id, scope->mod_id, cfg->name, \
            cfg->name_zh, cfg->name_en, cfg->description_zh, cfg->description_en, description)) goto fail; \
    mod->registered = true; return true; \
    fail: terraria_language_manager_remove_texts(h); \
    terraria_##kind##_manager_unregister_##kind(h); return false
#define TERRARIA_MOD_INT(field) \
    if (!terraria_mod_number(kind, h, cfg->zero_fields, #field, PATCH_INT32, &cfg->field, cfg->field != 0)) goto fail
#define TERRARIA_MOD_FLOAT(field) \
    if (!terraria_mod_number(kind, h, cfg->zero_fields, #field, PATCH_FLOAT, &cfg->field, cfg->field != 0)) goto fail
#define TERRARIA_MOD_BOOL(field) \
    if (!terraria_mod_boolean(kind, h, #field, cfg->field)) goto fail

static inline bool terraria_mod_add_item(const terraria_mod_scope_t *scope,
        terraria_mod_item_t *mod) {
    const terraria_mod_item_t *cfg = mod;
    TERRARIA_MOD_START(item, item_ops);
    h->has_tooltip = cfg->description_zh || cfg->description_en;
    h->sacrifice_count = cfg->sacrifice_count;
    h->item_ops.set_defaults = cfg->set_defaults;
    h->item_ops.use = cfg->use;
    h->item_ops.can_use = cfg->can_use;
    if (!terraria_item_manager_register_item(h)) return false;
    const terraria_content_kind_t kind = TERRARIA_CONTENT_ITEM;
    TERRARIA_MOD_INT(damage); TERRARIA_MOD_INT(crit); TERRARIA_MOD_INT(useTime);
    TERRARIA_MOD_INT(useAnimation); TERRARIA_MOD_INT(useStyle); TERRARIA_MOD_INT(maxStack);
    TERRARIA_MOD_INT(mana); TERRARIA_MOD_FLOAT(knockBack);
    if (!terraria_content_set_default(kind, h, "rare", PATCH_INT32, &cfg->rare))
        goto fail;
    TERRARIA_MOD_FLOAT(shootSpeed); TERRARIA_MOD_BOOL(autoReuse); TERRARIA_MOD_BOOL(noMelee);
    TERRARIA_MOD_BOOL(consumable); TERRARIA_MOD_BOOL(accessory);
    if (cfg->shoot && !terraria_content_set_reference(kind, h, "shoot", TERRARIA_CONTENT_PROJECTILE, cfg->shoot, 0)) goto fail;
    if (cfg->create_tile && !terraria_content_set_reference(kind, h, "createTile", TERRARIA_CONTENT_TILE, cfg->create_tile, -1)) goto fail;
    if (!cfg->shoot && cfg->shoot_id && !terraria_content_set_default(kind, h, "shoot", PATCH_INT32, &cfg->shoot_id)) goto fail;
    if (!cfg->create_tile && cfg->create_tile_id && !terraria_content_set_default(kind, h, "createTile", PATCH_INT32, &cfg->create_tile_id)) goto fail;
    if (cfg->use_sound && !terraria_content_bind_vanilla_sound(kind, h, "UseSound", cfg->use_sound)) goto fail;
    if (cfg->use_audio && !terraria_content_bind_sound(kind, h, TERRARIA_SOUND_USE, cfg->use_audio)) goto fail;
    if (cfg->prefix_class) terraria_item_manager_set_prefix_class(h, cfg->prefix_class);
    if (cfg->equipment_slot) {
        char *path = terraria_mod_resource_path(cfg->resource_directory, cfg->equipment_texture);
        bool ok = path && terraria_item_manager_set_equipment(h, cfg->equipment_slot,
            cfg->equipment_index, path, cfg->equipment_frames > 0 ? cfg->equipment_frames : 1);
        free(path);
        if (!ok) goto fail;
    }
    if ((cfg->hold && !terraria_item_manager_set_hold_callback(h, cfg->hold)) ||
        (cfg->update_inventory && !terraria_item_manager_set_inventory_callback(h, cfg->update_inventory)) ||
        (cfg->update_accessory && !terraria_item_manager_set_equip_effect(h, cfg->update_accessory)) ||
        (cfg->shoot_callback && !terraria_item_manager_set_shoot_callback(h, cfg->shoot_callback)) ||
        (cfg->modify_shoot_stats && !terraria_item_manager_set_shoot_stats_callback(h, cfg->modify_shoot_stats)) ||
        (cfg->consume && !terraria_item_manager_set_consume_callback(h, cfg->consume)) ||
        (cfg->can_pickup && !terraria_item_manager_set_pickup_callback(h, cfg->can_pickup)) ||
        (cfg->can_stack && !terraria_item_manager_set_stack_callback(h, cfg->can_stack)) ||
        (cfg->open_bag && !terraria_item_manager_set_bag_callback(h, cfg->open_bag)) ||
        (cfg->tooltip && !terraria_item_manager_set_tooltip_callback(h, cfg->tooltip)) ||
        (cfg->shimmer_target && !terraria_item_manager_set_shimmer_target(h, cfg->shimmer_target, 0)) ||
        (cfg->events && !terraria_item_manager_set_events(h, cfg->events))) goto fail;
    if (!terraria_mod_text(h, "item_name", scope->modloader_id, scope->mod_id, cfg->name,
            cfg->name_zh ? cfg->name_zh : cfg->display_name,
            cfg->name_en ? cfg->name_en : cfg->display_name,
            cfg->description_zh, cfg->description_en, "item_tooltip")) goto fail;
    mod->registered = true;
    return true;
fail:
    terraria_language_manager_remove_texts(h);
    terraria_item_manager_unregister_item(h);
    return false;
}

static inline bool terraria_mod_add_projectile(const terraria_mod_scope_t *scope,
        terraria_mod_projectile_t *mod) {
    const terraria_mod_projectile_t *cfg = mod;
    TERRARIA_MOD_START(projectile, projectile_ops);
    h->frames = cfg->frames; h->no_ai_hook = cfg->no_ai;
    h->ai_after_vanilla = cfg->vanilla_ai;
    h->projectile_ops.set_defaults = cfg->set_defaults; h->projectile_ops.ai = cfg->ai;
    h->projectile_ops.on_kill = cfg->on_kill; h->projectile_ops.on_hit_npc = cfg->on_hit_npc;
    h->projectile_ops.on_hit_player = cfg->on_hit_player;
    h->projectile_ops.on_tile_collide = cfg->on_tile_collide;
    if (!terraria_projectile_manager_register_projectile(h)) return false;
    const terraria_content_kind_t kind = TERRARIA_CONTENT_PROJECTILE;
    TERRARIA_MOD_INT(width); TERRARIA_MOD_INT(height); TERRARIA_MOD_INT(damage);
    TERRARIA_MOD_INT(timeLeft); TERRARIA_MOD_INT(penetrate); TERRARIA_MOD_INT(aiStyle);
    TERRARIA_MOD_FLOAT(knockBack); TERRARIA_MOD_BOOL(friendly);
    TERRARIA_MOD_BOOL(hostile); TERRARIA_MOD_BOOL(tileCollide);
    if (cfg->kill_sound && !terraria_content_bind_vanilla_sound(kind, h, "KillSound", cfg->kill_sound)) goto fail;
    if (cfg->kill_audio && !terraria_content_bind_sound(kind, h, TERRARIA_SOUND_DEATH, cfg->kill_audio)) goto fail;
    if (!terraria_mod_text(h, "proj_name", scope->modloader_id, scope->mod_id, cfg->name,
                           cfg->name_zh, cfg->name_en, NULL, NULL, NULL)) goto fail;
    if ((cfg->pre_ai || cfg->post_ai) &&
        !terraria_projectile_manager_set_ai_callbacks(h, cfg->pre_ai, cfg->post_ai)) goto fail;
    if ((cfg->pre_draw || cfg->post_draw) &&
        !terraria_projectile_manager_set_draw_callbacks(h, cfg->pre_draw, cfg->post_draw)) goto fail;
    if (cfg->on_spawn && !terraria_projectile_manager_set_spawn_callback(h, cfg->on_spawn)) goto fail;
    mod->registered = true;
    return true;
fail:
    terraria_language_manager_remove_texts(h);
    terraria_projectile_manager_unregister_projectile(h);
    return false;
}

static inline bool terraria_mod_add_npc(const terraria_mod_scope_t *scope,
        terraria_mod_npc_t *mod) {
    const terraria_mod_npc_t *cfg = mod;
    TERRARIA_MOD_START(npc, npc_ops);
    h->frames = cfg->frames; h->ai_after_vanilla = cfg->vanilla_ai;
    h->auto_facing = cfg->auto_facing; h->spawn_weight = cfg->spawn_weight;
    h->spawn_time = cfg->spawn_time; h->spawn_depth = cfg->spawn_depth; h->spawn_biomes = cfg->spawn_biomes;
    h->npc_ops.set_defaults = cfg->set_defaults; h->npc_ops.ai = cfg->ai;
    h->npc_ops.on_death = cfg->on_death; h->npc_ops.can_spawn = cfg->can_spawn;
    if (!terraria_npc_manager_register_npc(h)) return false;
    const terraria_content_kind_t kind = TERRARIA_CONTENT_NPC;
    TERRARIA_MOD_INT(width); TERRARIA_MOD_INT(height); TERRARIA_MOD_INT(lifeMax);
    TERRARIA_MOD_INT(damage); TERRARIA_MOD_INT(defense); TERRARIA_MOD_INT(aiStyle);
    TERRARIA_MOD_FLOAT(knockBackResist); TERRARIA_MOD_FLOAT(value);
    TERRARIA_MOD_BOOL(friendly); TERRARIA_MOD_BOOL(boss);
    if (cfg->hit_sound && !terraria_content_bind_vanilla_sound(kind, h, "HitSound", cfg->hit_sound)) goto fail;
    if (cfg->death_sound && !terraria_content_bind_vanilla_sound(kind, h, "DeathSound", cfg->death_sound)) goto fail;
    if (cfg->hit_audio && !terraria_content_bind_sound(kind, h, TERRARIA_SOUND_HIT, cfg->hit_audio)) goto fail;
    if (cfg->death_audio && !terraria_content_bind_sound(kind, h, TERRARIA_SOUND_DEATH, cfg->death_audio)) goto fail;
    if (!terraria_mod_text(h, "npc_name", scope->modloader_id, scope->mod_id, cfg->name,
            cfg->name_zh, cfg->name_en, cfg->description_zh, cfg->description_en, "npc_bestiary")) goto fail;
    if (cfg->town_moods)
        terraria_language_manager_npc_moods(h, scope->modloader_id, scope->mod_id, cfg->name);
    if (cfg->town && !terraria_npc_manager_configure_town(h, cfg->town)) goto fail;
    if (cfg->loot_count && !terraria_npc_manager_set_loot(h, cfg->loot, cfg->loot_count)) goto fail;
    if (cfg->extra)
        h->npc_ops.init_static = terraria_mod_npc_init_static;
    if (cfg->shop_count && !terraria_npc_manager_set_named_shop(h, cfg->shop, cfg->shop_count,
                                                               cfg->shop_condition)) goto fail;
    if ((cfg->pre_ai || cfg->post_ai) &&
        !terraria_npc_manager_set_ai_callbacks(h, cfg->pre_ai, cfg->post_ai)) goto fail;
    if ((cfg->pre_draw || cfg->post_draw) &&
        !terraria_npc_manager_set_draw_callbacks(h, cfg->pre_draw, cfg->post_draw)) goto fail;
    if (cfg->on_spawn && !terraria_npc_manager_set_spawn_callback(h, cfg->on_spawn)) goto fail;
    mod->registered = true;
    return true;
fail:
    terraria_language_manager_remove_texts(h);
    terraria_npc_manager_unregister_npc(h);
    return false;
}

static inline bool terraria_mod_add_buff(const terraria_mod_scope_t *scope,
        terraria_mod_buff_t *mod) {
    const terraria_mod_buff_t *cfg = mod;
    TERRARIA_MOD_START(buff, buff_ops);
    h->debuff = cfg->debuff; h->no_time_display = cfg->no_time_display; h->pvp = cfg->pvp;
    h->light_pet = cfg->light_pet; h->vanity_pet = cfg->vanity_pet;
    h->persist_on_death = cfg->persist_on_death; h->priority = cfg->priority; h->group = cfg->group;
    h->has_desc = cfg->description_zh || cfg->description_en;
    h->buff_ops.apply = cfg->apply; h->buff_ops.update = cfg->update;
    if (!terraria_buff_manager_register_buff(h)) return false;
    if ((cfg->reapply_cap && !terraria_buff_manager_set_reapply_cap(h, cfg->reapply_cap)) ||
        (cfg->npc_reapply_cap && !terraria_buff_manager_set_npc_reapply_cap(h, cfg->npc_reapply_cap)) ||
        (cfg->update_npc && !terraria_buff_manager_set_npc_update(h, cfg->update_npc))) goto fail;
    if (!terraria_mod_text(h, "buff_name", scope->modloader_id, scope->mod_id, cfg->name,
            cfg->name_zh, cfg->name_en, cfg->description_zh, cfg->description_en, "buff_tooltip")) goto fail;
    mod->registered = true;
    return true;
fail:
    terraria_language_manager_remove_texts(h);
    terraria_buff_manager_unregister_buff(h);
    return false;
}

static inline patch_handle_t terraria_mod_tile_outline(terraria_tile_handle_t *tile) {
    const terraria_mod_tile_t *mod = (const terraria_mod_tile_t *)tile;
    char *path = terraria_mod_resource_path(mod->resource_directory, mod->outline_texture);
    if (!path) return PATCH_NULL;
    patch_handle_t mask = terraria_asset_load_png(path);
    free(path);
    return mask;
}

static inline bool terraria_mod_add_tile(const terraria_mod_scope_t *scope,
        terraria_mod_tile_t *mod) {
    const terraria_mod_tile_t *cfg = mod;
    TERRARIA_MOD_START(tile, tile_ops);
    h->solid = cfg->solid; h->solid_top = cfg->solid_top; h->merge_dirt = cfg->merge_dirt;
    h->block_light = cfg->block_light; h->frame_important = cfg->frame_important;
    h->cut = cfg->cut; h->no_fail = cfg->no_fail; h->no_attach = cfg->no_attach;
    h->table = cfg->table; h->lava_death = cfg->lava_death; h->water_death = cfg->water_death;
    h->interactable = cfg->interactable || cfg->on_interact; h->min_pick = cfg->min_pick; h->mine_resist = cfg->mine_resist;
    h->container = cfg->container;
    h->drop_stack = cfg->drop_stack; h->drop_item_name = cfg->drop_item_name;
    h->drop_item_id = cfg->drop_item_id;
    h->tile_width = cfg->tile_width; h->tile_height = cfg->tile_height; h->object_style = cfg->object_style;
    h->has_map_name = cfg->name_zh || cfg->name_en;
    h->has_map_color = cfg->has_map_color;
    h->map_r = cfg->map_r; h->map_g = cfg->map_g; h->map_b = cfg->map_b;
    h->tile_ops.on_interact = cfg->on_interact; h->tile_ops.get_drop = cfg->get_drop;
    h->tile_ops.get_light = cfg->get_light;
    const bool outline = cfg->outline_texture && cfg->outline_texture[0];
    if (!terraria_tile_manager_register_with_outline(h, outline ? terraria_mod_tile_outline : NULL))
        return false;
    if ((cfg->merge_count || cfg->merge_id_count || cfg->adjacent_count || cfg->adjacent_id_count) &&
        !terraria_tile_manager_set_references(h, cfg->drop_item_name, cfg->merge_names, cfg->merge_count,
            cfg->merge_ids, cfg->merge_id_count, cfg->adjacent_names, cfg->adjacent_count,
            cfg->adjacent_ids, cfg->adjacent_id_count)) goto fail;
    if ((cfg->can_place || cfg->can_kill) && !terraria_tile_manager_set_rules(h, cfg->can_place, cfg->can_kill)) goto fail;
    if (cfg->on_wire && !terraria_tile_manager_set_wire_callback(h, cfg->on_wire)) goto fail;
    if (cfg->random_update && !terraria_tile_manager_set_random_update_callback(h, cfg->random_update)) goto fail;
    if (cfg->animation_frames) {
        bool ok = cfg->interaction_animation
            ? terraria_tile_manager_set_interaction_animation(h, cfg->animation_frames,
                cfg->animation_height, cfg->animation_ticks)
            : terraria_tile_manager_set_animation(h, cfg->animation_frames,
                cfg->animation_height, cfg->animation_ticks);
        if (!ok) goto fail;
    }
    if (!terraria_mod_text(h, "tile_name", scope->modloader_id, scope->mod_id, cfg->name,
                           cfg->name_zh, cfg->name_en, NULL, NULL, NULL)) goto fail;
    mod->registered = true;
    return true;
fail:
    terraria_language_manager_remove_texts(h);
    terraria_tile_manager_unregister_tile(h);
    return false;
}

static inline bool terraria_mod_add_prefix(const terraria_mod_scope_t *scope,
        terraria_mod_prefix_t *mod) {
    const terraria_mod_prefix_t *cfg = mod;
    if (!mod || mod->registered || !cfg || !scope || !scope->modloader_id || !scope->mod_id || !cfg->name) return false;
    terraria_prefix_handle_t *h = &mod->handle;
    memset(h, 0, sizeof(*h));
    h->parent_modloader_id = scope->modloader_id; h->parent_id = scope->mod_id;
    h->internal_name = cfg->name; h->runtime_id = -1; h->category = cfg->category;
    h->prefix_ops = cfg->callbacks;
    TERRARIA_MOD_FINISH(prefix, "prefix_name", NULL);
}

/* 注销时同时清理属性、音效和本地化。 */
#define TERRARIA_MOD_REMOVE(kind) \
    static inline bool terraria_mod_remove_##kind(terraria_mod_##kind##_t *mod) { \
        if (!mod || !mod->registered || !terraria_##kind##_manager_unregister_##kind(&mod->handle)) return false; \
        terraria_language_manager_remove_texts(&mod->handle); mod->registered = false; return true; \
    }
TERRARIA_MOD_REMOVE(item)
TERRARIA_MOD_REMOVE(projectile)
TERRARIA_MOD_REMOVE(npc)
TERRARIA_MOD_REMOVE(buff)
TERRARIA_MOD_REMOVE(tile)
TERRARIA_MOD_REMOVE(prefix)
#undef TERRARIA_MOD_REMOVE
#undef TERRARIA_MOD_START
#undef TERRARIA_MOD_FINISH
#undef TERRARIA_MOD_INT
#undef TERRARIA_MOD_FLOAT
#undef TERRARIA_MOD_BOOL
#endif
