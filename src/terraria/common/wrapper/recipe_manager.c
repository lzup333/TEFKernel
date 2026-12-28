/*******************************************************************************
 * tefkernel - recipe_manager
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
 * Created: 2026/9/15
 *******************************************************************************/

#include <stdlib.h>
#include <string.h>

#include "internal/terraria/wrapper/recipe_manager.h"
#include "internal/log.h"
#include "internal/terraria/wrapper/item_manager.h"

#include "patchlib/field.h"
#include "patchlib/il2cpp_api.h"
#include "patchlib/method.h"
#include "patchlib/property.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/dictionary.h"
#include "patchlib/struct/list.h"
#include "patchlib/struct/string.h"
#include "terraria/wrapper/item_manager.h"
#include "terraria/wrapper/recipe_manager.h"

static int recipe_ref_id(terraria_recipe_ref_t ref, terraria_content_kind_t kind) {
    return ref.name && ref.name[0] ? terraria_content_resolve(kind, ref.name) : ref.id;
}

typedef struct named_group {
    char *name, *label;
    terraria_recipe_ref_t *items;
    size_t count;
    int id, representative;
    struct named_group *next;
} named_group_t;

static named_group_t *named_groups;

static char *copy_name(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

static void free_named_group(named_group_t *g) {
    for (size_t i = 0; i < g->count; ++i)
        free((void *)g->items[i].name);
    free(g->items);
    free(g->name);
    free(g->label);
    free(g);
}

bool terraria_recipe_register_named_group(const char *name, const char *label,
                                         const terraria_recipe_ref_t *items, size_t count) {
    if (!name || !*name || !label || !*label || !items || !count) return false;
    named_group_t **link = &named_groups;
    while (*link && strcmp((*link)->name, name) < 0) link = &(*link)->next;
    if (*link && !strcmp((*link)->name, name)) return false;
    named_group_t *g = calloc(1, sizeof(*g));
    if (!g) return false;
    g->name = copy_name(name);
    g->label = copy_name(label);
    g->items = calloc(count, sizeof(*g->items));
    if (!g->name || !g->label || !g->items) { free_named_group(g); return false; }
    for (size_t i = 0; i < count; ++i) {
        g->items[i] = items[i];
        g->items[i].name = copy_name(items[i].name);
        if (items[i].name && !g->items[i].name) { free_named_group(g); return false; }
        ++g->count;
    }
    g->id = -1;
    g->next = *link;
    *link = g;
    return true;
}

bool terraria_recipe_unregister_named_group(const char *name) {
    if (!name) return false;
    for (named_group_t **link = &named_groups; *link; link = &(*link)->next) {
        if (strcmp((*link)->name, name)) continue;
        named_group_t *g = *link;
        *link = g->next;
        free_named_group(g);
        return true;
    }
    return false;
}

/* 按名称排序注册，保证两端的材料组编号顺序一致。 */
void terraria_recipe_apply_named_groups(void) {
    for (named_group_t *g = named_groups; g; g = g->next) {
        if (g->id >= 0) continue;
        int *ids = malloc(g->count * sizeof(*ids));
        if (!ids) continue;
        size_t n = 0;
        for (size_t i = 0; i < g->count; ++i) {
            int id = recipe_ref_id(g->items[i], TERRARIA_CONTENT_ITEM);
            if (id <= 0) { n = 0; break; }
            size_t j = 0;
            while (j < n && ids[j] != id) ++j;
            if (j == n) ids[n++] = id;
        }
        if (n) {
            g->id = terraria_recipe_register_group(g->label, ids, (int)n);
            g->representative = ids[0];
        }
        free(ids);
    }
}

bool terraria_recipe_add_config(const terraria_recipe_config_t *config,
                                terraria_recipe_condition_t condition, void *user) {
    if (!config || !config->materials || !config->material_count ||
        config->material_count > 15 || config->result_count <= 0)
        return false;
    terraria_recipe_apply_named_groups();
    int result = recipe_ref_id(config->result, TERRARIA_CONTENT_ITEM);
    int station = recipe_ref_id(config->station, TERRARIA_CONTENT_TILE);
    if (result <= 0 || (config->station.name && station < 0))
        return false;
    int materials[30], groups[15], group_count = 0;
    for (size_t i = 0; i < config->material_count; ++i) {
        const terraria_recipe_ingredient_t *m = &config->materials[i];
        int group = -1;
        int id = -1;
        if (m->group) {
            if (strchr(m->group, ':')) {
                for (named_group_t *g = named_groups; g; g = g->next)
                    if (!strcmp(g->name, m->group) && g->id >= 0) {
                        group = g->id;
                        id = g->representative;
                        break;
                    }
            } else id = terraria_recipe_resolve_vanilla_group(m->group, &group);
        } else id = recipe_ref_id(m->item, TERRARIA_CONTENT_ITEM);
        if (id <= 0 || m->count <= 0)
            return false;
        if (group >= 0) {
            for (int j = 0; j < group_count; ++j)
                if (groups[j] == group)
                    return false;
            groups[group_count++] = group;
        }
        materials[i * 2] = id;
        materials[i * 2 + 1] = m->count;
    }
    if (condition && !terraria_recipe_set_condition(condition, user))
        return false;
    terraria_recipe_set_result(result, config->result_count);
    terraria_recipe_set_material(materials, (int)config->material_count);
    if (group_count)
        terraria_recipe_set_groups(groups, group_count);
    terraria_recipe_set_station(station);
    terraria_recipe_set_environment(config->environment);
    terraria_recipe_add();
    return true;
}

static tefstd_vector_t g_recipe_callback;

static patch_handle_t set_ingredients =
        PATCH_NULL; // void SetIngredients(params int[] ingredients)

static patch_handle_t set_crafting_station =
        PATCH_NULL; // void SetCraftingStation(int tileType)

static patch_handle_t add_recipe = PATCH_NULL; // static void AddRecipe()

static patch_handle_t max_recipes_f = PATCH_NULL;
static patch_handle_t num_recipes_f = PATCH_NULL;

static patch_handle_t current_recipe_f = PATCH_NULL;
static patch_handle_t create_item_f = PATCH_NULL;

static patch_handle_t stack_f = PATCH_NULL;
static patch_handle_t set_defaults = PATCH_NULL;

static patch_handle_t is_a_material_f = PATCH_NULL;

static patch_handle_t recipe_f = PATCH_NULL;
static patch_handle_t available_recipe_f = PATCH_NULL;

static patch_handle_t recipe_cls = PATCH_NULL;
static patch_handle_t m_recipe_ctor = PATCH_NULL;
static patch_handle_t f_accepted_groups = PATCH_NULL;
static patch_handle_t recipe_groups_cls = PATCH_NULL;
static patch_handle_t m_group_placeholder = PATCH_NULL;
static patch_handle_t m_group_id = PATCH_NULL;
static patch_handle_t m_group_ctor = PATCH_NULL;
static patch_handle_t m_group_register = PATCH_NULL;

#if defined(__ANDROID__)
/* 手机端 Recipe.maxRecipes 是 const 3700，无法像桌面端那样抬高；FindRecipes
 * 的循环上限被编译成立即数，超过 3700 的配方原版永远扫不到。这里在原版扫描
 * 结束后补扫 [3700, numRecipes)，把满足条件的配方追加进 availableRecipe。 */
static patch_handle_t available_recipe_y_f = PATCH_NULL;
static patch_handle_t m_get_available_recipe = PATCH_NULL;
static patch_handle_t m_set_available_recipe = PATCH_NULL;
static patch_handle_t m_get_focus_recipe = PATCH_NULL;
static patch_handle_t m_get_local_player = PATCH_NULL;
static patch_handle_t m_get_in_guide_menu = PATCH_NULL;
static patch_handle_t m_collect_items = PATCH_NULL;
static patch_handle_t m_meets_tile = PATCH_NULL;
static patch_handle_t m_meets_env = PATCH_NULL;
static patch_handle_t m_enough_items = PATCH_NULL;
static patch_handle_t m_add_available = PATCH_NULL;
static patch_handle_t m_refocus = PATCH_NULL;

/* 向导「材料→可合成」模式：CollectGuideRecipes 的循环上限同样被编译成
 * const 3700，末尾的 Mod 配方（现在统一追加在原版配方之后）原版扫不到。
 * 在原版扫描结束后补扫 [3700, numRecipes) 并追加进 availableRecipe。 */
static patch_handle_t m_collect_guide = PATCH_NULL;
static patch_handle_t guide_item_f = PATCH_NULL;    /* Main.guideItem */
static patch_handle_t m_get_guide_item = PATCH_NULL;/* Main.guideItem（属性兜底） */
static patch_handle_t item_type_f = PATCH_NULL;     /* Item.type */
static patch_handle_t required_item_f = PATCH_NULL; /* Recipe.requiredItem */
static patch_handle_t f_guide_quick_lookup = PATCH_NULL;
static patch_handle_t f_recipe_groups = PATCH_NULL;
static patch_handle_t m_group_contains = PATCH_NULL;
static patch_handle_t f_group_fake_id_offset = PATCH_NULL;
static patch_handle_t num_available_f = PATCH_NULL; /* Main.numAvailableRecipes */
/* 手机端 Main.numAvailableRecipes 是静态属性（get/set 转发到
 * LocalUserGameState），没有同名字段；这里同时保留字段与属性两条路径。 */
static patch_handle_t m_get_num_available = PATCH_NULL;
static patch_handle_t m_set_num_available = PATCH_NULL;

/* 合成过滤器（点击工作台后的按台筛选，PE 独有）与变体刷新补扫。 */
static patch_handle_t required_tile_f = PATCH_NULL;    /* Recipe.requiredTile (int) */
static patch_handle_t need_water_f = PATCH_NULL;       /* Recipe.needWater (bool) */
static patch_handle_t need_honey_f = PATCH_NULL;       /* Recipe.needHoney (bool) */
static patch_handle_t need_lava_f = PATCH_NULL;        /* Recipe.needLava (bool) */
static patch_handle_t m_get_allowed_tiles = PATCH_NULL;/* Recipe.AllowedRequiredTileIdsForFilter */
static patch_handle_t m_refresh = PATCH_NULL;          /* Item.Refresh() */

static int g_vanilla_max_recipes = 3700;
static int g_old_focus_recipe = 0;
static int g_last_added_beyond = -1;
static bool g_scan_beyond_max = false;
static bool g_guide_scan_beyond_max = false;

static bool find_recipes_prefix(patch_handle_t this, void **args,
                                const patch_method_signature_t *sig_info,
                                void *result);
static void find_recipes_postfix(patch_handle_t this, void **args, void *result,
                                 const patch_method_signature_t *sig_info);

static bool collect_guide_prefix(patch_handle_t this, void **args,
                                 const patch_method_signature_t *sig_info,
                                 void *result);
static void collect_guide_postfix(patch_handle_t this, void **args,
                                  void *result,
                                  const patch_method_signature_t *sig_info);
#endif

static void ensure_recipe_capacity(void);

#if !defined(__ANDROID__)
static void resize_crafting_ui_recipe_y(int new_size);
static void resize_new_crafting_ui_lookup(int new_size);
#endif

static bool recipe_add_prefix(patch_handle_t this, void **args,
                              const patch_method_signature_t *sig_info,
                              void *result);

static bool g_recipe_callbacks_added = false;
static bool g_finalize_hook_active = false;

typedef struct recipe_condition_entry {
    patch_handle_t recipe;
    terraria_recipe_condition_t callback;
    void *user;
#if defined(__ANDROID__)
    void *pin;
#endif
    struct recipe_condition_entry *next;
} recipe_condition_entry;

static recipe_condition_entry *g_recipe_conditions;
static patch_handle_t m_condition_local_player = PATCH_NULL;
#if !defined(__ANDROID__)
static patch_handle_t m_recipe_reference_equals = PATCH_NULL;
#endif
static patch_hook_id_t h_recipe_environment = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_recipe_craft = PATCH_HOOK_INVALID_ID;

#if !defined(__ANDROID__)
// 背包每帧遍历全部配方。仅让带自定义条件的实例进入本机回调。
static void filter_recipe_instance(patch_handle_t recipe, bool enabled) {
    static patch_handle_t filter;
    static bool initialized;
    if (!initialized) {
        patch_handle_t cls = patchlib_type_get_type("tefloader", "HookManager");
        if (cls) {
            filter = patchlib_type_get_method_by_param_count(cls, "SetPostfixTarget", 3);
            patchlib_free(cls);
        }
        initialized = true;
    }
    if (filter) {
        void *args[] = { &h_recipe_environment, &recipe, &enabled };
        patchlib_method_invoke_args(filter, PATCH_NULL, NULL, args);
    }
}
#endif

static void remove_recipe_conditions(void *user) {
    recipe_condition_entry **link = &g_recipe_conditions;
    while (*link) {
        recipe_condition_entry *entry = *link;
        if (user && entry->user != user) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
#if defined(__ANDROID__)
        il2cpp_gchandle_free(entry->pin);
#else
        filter_recipe_instance(entry->recipe, false);
#endif
        patchlib_free(entry->recipe);
        free(entry);
    }
}

static recipe_condition_entry *find_recipe_condition(patch_handle_t recipe) {
    for (recipe_condition_entry *entry = g_recipe_conditions; entry; entry = entry->next) {
#if defined(__ANDROID__)
        if (entry->recipe == recipe)
            return entry;
#else
        uint64_t same = 0;
        void *args[] = {&entry->recipe, &recipe};
        if (patchlib_method_invoke_args(m_recipe_reference_equals, PATCH_NULL, &same, args) && same)
            return entry;
#endif
    }
    return NULL;
}

static void recipe_environment_postfix(patch_handle_t instance, void **args, void *result,
                                       const patch_method_signature_t *signature) {
    (void)signature;
    if (!result || !*(bool *)result || !g_recipe_conditions || !args || !args[0])
        return;
#if defined(__ANDROID__)
    (void)instance;
    if (!args[1])
        return;
    patch_handle_t recipe = *(patch_handle_t *)args[1];
#else
    patch_handle_t recipe = instance;
#endif
    recipe_condition_entry *entry = find_recipe_condition(recipe);
    if (entry)
        *(bool *)result = entry->callback(*(patch_handle_t *)args[0], entry->user);
}

static bool recipe_craft_prefix(patch_handle_t instance, void **args,
                                const patch_method_signature_t *signature, void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (!g_recipe_conditions || !args || !args[0])
        return false;
    recipe_condition_entry *entry = find_recipe_condition(*(patch_handle_t *)args[0]);
    if (!entry)
        return false;
    patch_handle_t player = PATCH_NULL;
    const bool allowed = patchlib_method_invoke_args(m_condition_local_player, PATCH_NULL, &player, NULL) &&
                         player && entry->callback(player, entry->user);
    patchlib_free(player);
    return !allowed;
}

static bool add_mod_recipes_prefix(patch_handle_t this, void **args,
                                   const patch_method_signature_t *sig_info,
                                   void *result);

/* SetupRecipes 每次重建配方表时允许回调再写入一次（否则会重复追加）；
 * 同时避免 Mod 自己调用 CreateRequiredItemQuickLookups 时误触发回调。
 * 若收尾方法挂不上（g_finalize_hook_active=false），则退回旧行为在这里写入。 */
static bool setup_recipes_prefix(patch_handle_t this, void **args,
                                 const patch_method_signature_t *sig_info,
                                 void *result) {
    g_recipe_callbacks_added = false;
    remove_recipe_conditions(NULL);
    if (!g_finalize_hook_active)
        return add_mod_recipes_prefix(this, args, sig_info, result);
    (void) this;
    (void) args;
    (void) sig_info;
    (void) result;
    return false;
}

/* 所有 Mod 配方都追加在**原版配方之后**再写入：
 *   SetupRecipes 末尾会先跑 CreateReverseWallRecipes / CreateReversePlatformRecipes，
 *   再进入 CreateRequiredItemQuickLookups / UpdateWhichItemsAreMaterials 等收尾。
 *   把回调挂到 CreateRequiredItemQuickLookups 上，等价于 tModLoader 的
 *   RecipeLoader.AddRecipes() 插入点：
 *     - 原版配方索引保持 0..N-1 不变，不会把原版尾部挤到 maxRecipes 之外；
 *     - 随后的 quickLookup / 材料标记 / 变体刷新会自动覆盖新配方。
 * 之前挂在 SetupRecipes 的 prefix 上，Mod 配方占据索引 0..C-1，把原版最后
 * 几条（如虚空保险库、部分肉后饰品）推到 3700 之后，手机端向导直接看不见。 */
static bool
add_mod_recipes_prefix(patch_handle_t this, void **args,
                       const patch_method_signature_t *sig_info,
                       void *result) {
    (void) this;
    (void) args;
    (void) sig_info;
    (void) result;
    if (g_recipe_callbacks_added)
        return false;
    g_recipe_callbacks_added = true;
    const int callback_count = (int) tefstd_vector_size(&g_recipe_callback);
    for (int i = 0; i < callback_count; ++i) {
        const terraria_recipe_manager_addrecipes_t callback =
                *(terraria_recipe_manager_addrecipes_t *) tefstd_vector_at(
                    &g_recipe_callback, i);
        if (callback)
            callback();
    }

    if (callback_count > 0)
        TEKLOG_DEBUG("recipe: %d Mod callback(s) applied after vanilla recipes",
                    callback_count);

    return false;
}

#if defined(__ANDROID__)
static bool invoke_bool_static(patch_handle_t method, void **args) {
    if (!patchlib_is_valid(method)) return false;
    bool out = false;
    patchlib_method_invoke_args(method, PATCH_NULL, &out, args);
    return out;
}

static patch_handle_t invoke_object_static(patch_handle_t method) {
    if (!patchlib_is_valid(method)) return PATCH_NULL;
    patch_handle_t out = PATCH_NULL;
    patchlib_method_invoke_args(method, PATCH_NULL, &out, NULL);
    return out;
}

/* Main.numAvailableRecipes：桌面端是静态字段，手机端是静态属性
 * （getter/setter 转发到 LocalUserGameState 实例）。两种都支持。 */
static int read_num_available_recipes(void) {
    int value = 0;
    if (patchlib_is_valid(num_available_f))
        patchlib_field_get_value(num_available_f, PATCH_NULL, &value);
    else if (patchlib_is_valid(m_get_num_available))
        patchlib_method_invoke_args(m_get_num_available, PATCH_NULL, &value,
                                    NULL);
    return value;
}

static bool num_available_recipes_available(void) {
    return patchlib_is_valid(num_available_f) ||
           (patchlib_is_valid(m_get_num_available) &&
            patchlib_is_valid(m_set_num_available));
}

static void write_num_available_recipes(int value) {
    if (patchlib_is_valid(num_available_f)) {
        patchlib_field_set_value(num_available_f, PATCH_NULL, &value);
        return;
    }
    if (patchlib_is_valid(m_set_num_available)) {
        int v = value;
        void *set_args[1] = {&v};
        patchlib_method_invoke_args(m_set_num_available, PATCH_NULL, NULL,
                                    set_args);
    }
}

/* 手机版点击工作台会设置 Recipe.AllowedRequiredTileIdsForFilter，之后合成
 * 列表只显示「以该工作台为合成台」的配方。原版 FindRecipes 在编译期循环里
 * 套了这道过滤，补扫必须照做，否则选台后 Mod 配方会无视筛选全部涌入。
 * 语义对齐 PC 版 NewCraftingUI.CraftStationRecipeFilter.Accepts：
 *   完全不需要台/液体 → 放行；requiredTile >= 0 → 必须在允许清单内；
 *   只需液体（无台） → 拒绝。允许清单为 null/空 = 未启用筛选，全放行。 */
static bool crafting_filter_allows(patch_handle_t recipe) {
    if (!patchlib_is_valid(m_get_allowed_tiles) ||
        !patchlib_is_valid(required_tile_f) || !patchlib_is_valid(recipe))
        return true;    /* 无法判定时不过滤，保持旧行为 */

    patch_handle_t list = invoke_object_static(m_get_allowed_tiles);
    if (!patchlib_is_valid(list))
        return true;

    bool allowed = true;
    patch_handle_t items = patchlib_list_get_array(list);
    patch_handle_t size_field = patchlib_type_get_field(
            il2cpp_object_get_class(list), "_size");
    int size = 0;
    if (patchlib_is_valid(size_field)) {
        patchlib_field_get_value(size_field, list, &size);
        patchlib_free(size_field);
    }
    if (!patchlib_is_valid(items) || size <= 0) {
        /* 清单为空：未启用筛选。 */
        if (patchlib_is_valid(items)) patchlib_free(items);
        patchlib_free(list);
        return true;
    }

    int tile = -1;
    patchlib_field_get_value(required_tile_f, recipe, &tile);
    if (tile < 0) {
        bool water = false, honey = false, lava = false;
        if (patchlib_is_valid(need_water_f))
            patchlib_field_get_value(need_water_f, recipe, &water);
        if (patchlib_is_valid(need_honey_f))
            patchlib_field_get_value(need_honey_f, recipe, &honey);
        if (patchlib_is_valid(need_lava_f))
            patchlib_field_get_value(need_lava_f, recipe, &lava);
        allowed = !water && !honey && !lava;
    } else {
        allowed = false;
        for (int i = 0; i < size; ++i) {
            int allowed_tile = 0;
            if (patchlib_array_at(items, (size_t) i, &allowed_tile) &&
                allowed_tile == tile) {
                allowed = true;
                break;
            }
        }
    }
    if (patchlib_is_valid(items)) patchlib_free(items);
    patchlib_free(list);
    return allowed;
}

/* 手机端 availableRecipe / availableRecipeY 长度都是 maxRecipes(3700)，
 * 超过 3700 个可选配方时要在原版扫描前先撑大，否则 AddToAvailableRecipes
 * 和后面的 UI 重排会越界。 */
static void grow_available_recipe_arrays(const int total) {
    patch_handle_t available = invoke_object_static(m_get_available_recipe);
    if (patchlib_is_valid(available) &&
        patchlib_array_length(available) < (size_t) total) {
        int zero = 0;
        patch_handle_t bigger =
                patchlib_array_resize(available, (size_t) total, &zero);
        if (patchlib_is_valid(bigger) &&
            patchlib_is_valid(m_set_available_recipe)) {
            void *set_args[1] = {&bigger};
            patchlib_method_invoke_args(m_set_available_recipe, PATCH_NULL,
                                        NULL, set_args);
        }
        if (patchlib_is_valid(available)) patchlib_free(available);
        available = bigger;
    }
    if (patchlib_is_valid(available)) patchlib_free(available);

    if (!patchlib_is_valid(available_recipe_y_f)) return;
    patch_handle_t y = PATCH_NULL;
    patchlib_field_get_value(available_recipe_y_f, PATCH_NULL, &y);
    if (patchlib_is_valid(y) && patchlib_array_length(y) < (size_t) total) {
        float zero = 0.0f;
        patch_handle_t bigger =
                patchlib_array_resize(y, (size_t) total, &zero);
        if (patchlib_is_valid(bigger))
            patchlib_field_set_value(available_recipe_y_f, PATCH_NULL, &bigger);
    }
    if (patchlib_is_valid(y)) patchlib_free(y);
}

static bool find_recipes_prefix(patch_handle_t this, void **args,
                                const patch_method_signature_t *sig_info,
                                void *result) {
    (void) this;
    (void) sig_info;
    (void) result;
    g_scan_beyond_max = false;

    const bool can_delay = (args && args[0]) ? *(bool *) args[0] : true;
    if (can_delay) return false;   /* 原版只是标记延迟，等它真正扫描时再补 */

    /* 向导「材料→可合成」模式走的是 CollectGuideRecipes，原版只扫前 3700 条；
     * 这里不能再把普通可合成配方追加进去，否则向导列表会混入无关配方。 */
    if (patchlib_is_valid(m_get_in_guide_menu)) {
        bool in_guide = false;
        patchlib_method_invoke_args(m_get_in_guide_menu, PATCH_NULL, &in_guide, NULL);
        if (in_guide) return false;
    }

    int total = 0;
    if (patchlib_is_valid(num_recipes_f))
        patchlib_field_get_value(num_recipes_f, PATCH_NULL, &total);
    if (total <= g_vanilla_max_recipes) {
        g_last_added_beyond = -1;
        return false;
    }

    grow_available_recipe_arrays(total);

    int focus = 0;
    if (patchlib_is_valid(m_get_focus_recipe))
        patchlib_method_invoke_args(m_get_focus_recipe, PATCH_NULL, &focus, NULL);

    int old_recipe = 0;
    patch_handle_t available = invoke_object_static(m_get_available_recipe);
    if (patchlib_is_valid(available)) {
        const size_t len = patchlib_array_length(available);
        if (len > 0) {
            size_t index = focus > 0 ? (size_t) focus : 0;
            if (index >= len) index = len - 1;
            patchlib_array_at(available, index, &old_recipe);
        }
        patchlib_free(available);
    }
    g_old_focus_recipe = old_recipe;
    g_scan_beyond_max = true;
    return false;
}

static void find_recipes_postfix(patch_handle_t this, void **args, void *result,
                                 const patch_method_signature_t *sig_info) {
    (void) this;
    (void) args;
    (void) result;
    (void) sig_info;
    if (!g_scan_beyond_max) return;
    g_scan_beyond_max = false;

    int total = 0;
    if (patchlib_is_valid(num_recipes_f))
        patchlib_field_get_value(num_recipes_f, PATCH_NULL, &total);
    if (total <= g_vanilla_max_recipes) return;

    patch_handle_t player = invoke_object_static(m_get_local_player);
    if (!patchlib_is_valid(player)) return;

    void *player_args[1] = {&player};
    patchlib_method_invoke_args(m_collect_items, PATCH_NULL, NULL, player_args);

    patch_handle_t recipes = PATCH_NULL;
    patchlib_field_get_value(recipe_f, PATCH_NULL, &recipes);
    int added = 0;
    if (patchlib_is_valid(recipes)) {
        for (int i = g_vanilla_max_recipes; i < total; ++i) {
            patch_handle_t recipe = PATCH_NULL;
            if (!patchlib_array_at(recipes, (size_t) i, &recipe) ||
                !patchlib_is_valid(recipe))
                break;

            void *recipe_args[2] = {&player, &recipe};
            bool ok = crafting_filter_allows(recipe) &&
                      invoke_bool_static(m_meets_tile, recipe_args) &&
                      invoke_bool_static(m_meets_env, recipe_args);
            if (ok) {
                void *recipe_only[1] = {&recipe};
                ok = invoke_bool_static(m_enough_items, recipe_only);
            }
            if (ok) {
                int index = i;
                void *index_args[1] = {&index};
                patchlib_method_invoke_args(m_add_available, PATCH_NULL, NULL,
                                            index_args);
                added++;
            }
            patchlib_free(recipe);
        }
        patchlib_free(recipes);
    }

    if (added != g_last_added_beyond) {
        TEKLOG_DEBUG("recipe: >maxRecipes scan %d/%d available (max=%d, total=%d)",
                    added, total - g_vanilla_max_recipes, g_vanilla_max_recipes,
                    total);
        g_last_added_beyond = added;
    }

    int old_recipe = g_old_focus_recipe;
    void *refocus_args[1] = {&old_recipe};
    patchlib_method_invoke_args(m_refocus, PATCH_NULL, NULL, refocus_args);

    patchlib_free(player);
}

/* 手机版 UpdateItemVariants 的循环上限编译成 const maxRecipes(3700)，超出
 * 部分的 createItem / requiredItem 不会 Refresh，物品变体名不刷新。
 * 在原版遍历后补做 [maxRecipes, numRecipes)。 */
static void update_item_variants_postfix(patch_handle_t this, void **args,
                                         void *result,
                                         const patch_method_signature_t *sig_info) {
    (void) this;
    (void) args;
    (void) result;
    (void) sig_info;
    if (!patchlib_is_valid(m_refresh) || !patchlib_is_valid(create_item_f) ||
        !patchlib_is_valid(required_item_f) || !patchlib_is_valid(recipe_f))
        return;
    int total = 0;
    if (patchlib_is_valid(num_recipes_f))
        patchlib_field_get_value(num_recipes_f, PATCH_NULL, &total);
    if (total <= g_vanilla_max_recipes)
        return;

    patch_handle_t recipes = PATCH_NULL;
    patchlib_field_get_value(recipe_f, PATCH_NULL, &recipes);
    if (!patchlib_is_valid(recipes))
        return;
    const size_t count = patchlib_array_length(recipes);
    for (size_t i = (size_t) g_vanilla_max_recipes;
         i < (size_t) total && i < count; ++i) {
        patch_handle_t recipe = PATCH_NULL;
        if (!patchlib_array_at(recipes, i, &recipe) ||
            !patchlib_is_valid(recipe))
            continue;
        patch_handle_t create_item = PATCH_NULL;
        patchlib_field_get_value(create_item_f, recipe, &create_item);
        if (patchlib_is_valid(create_item)) {
            patchlib_method_invoke_args(m_refresh, create_item, NULL, NULL);
            patchlib_free(create_item);
        }
        patch_handle_t required = PATCH_NULL;
        patchlib_field_get_value(required_item_f, recipe, &required);
        if (patchlib_is_valid(required)) {
            const size_t n = patchlib_array_length(required);
            for (size_t j = 0; j < n; ++j) {
                patch_handle_t item = PATCH_NULL;
                if (patchlib_array_at(required, j, &item) &&
                    patchlib_is_valid(item)) {
                    patchlib_method_invoke_args(m_refresh, item, NULL, NULL);
                    patchlib_free(item);
                }
            }
            patchlib_free(required);
        }
        patchlib_free(recipe);
    }
    patchlib_free(recipes);
}

/* 手机版 ClearAvailableRecipes 只清 [0, maxRecipes)。内核把 availableRecipe
 * 撑到 numRecipes 后尾部残留旧配方下标，聚焦/重排会读到脏数据；
 * 原版清空后把尾部一并清零。 */
static void clear_available_recipes_postfix(patch_handle_t this, void **args,
                                            void *result,
                                            const patch_method_signature_t *sig_info) {
    (void) this;
    (void) args;
    (void) result;
    (void) sig_info;
    if (!patchlib_is_valid(m_get_available_recipe))
        return;
    patch_handle_t available = invoke_object_static(m_get_available_recipe);
    if (!patchlib_is_valid(available))
        return;
    const size_t len = patchlib_array_length(available);
    int zero = 0;
    for (size_t i = (size_t) g_vanilla_max_recipes; i < len; ++i)
        patchlib_array_set(available, i, &zero);
    patchlib_free(available);
}

/* CollectGuideRecipes 前置：把 availableRecipe / availableRecipeY 按总配方数
 * 撑大，避免补扫追加时越界。原版主体的 0..3699 扫描保持不动。 */
static bool collect_guide_prefix(patch_handle_t this, void **args,
                                 const patch_method_signature_t *sig_info,
                                 void *result) {
    (void) this;
    (void) args;
    (void) sig_info;
    (void) result;
    g_guide_scan_beyond_max = false;

    int total = 0;
    if (patchlib_is_valid(num_recipes_f))
        patchlib_field_get_value(num_recipes_f, PATCH_NULL, &total);
    if (total <= g_vanilla_max_recipes)
        return false;

    grow_available_recipe_arrays(total);
    g_guide_scan_beyond_max = true;
    return false;
}

/* 向导沿用原版快查表：普通材料比较 ID，配方组检查组内成员。 */
static bool guide_matches_material(patch_handle_t recipe, int guide_type,
                                   patch_handle_t groups, int fake_id_offset) {
    patch_handle_t lookup = PATCH_NULL;
    patchlib_field_get_value(f_guide_quick_lookup, recipe, &lookup);
    if (!patchlib_is_valid(lookup))
        return false;

    bool matched = false;
    /* RequiredItemEntry 由两个 Int32 组成，顺序是材料或组 ID、数量。 */
    if (patchlib_array_element_size(lookup) == 2 * sizeof(int)) {
        const size_t count = patchlib_array_length(lookup);
        for (size_t i = 0; i < count && !matched; ++i) {
            int entry[2];
            if (!patchlib_array_at(lookup, i, entry) || entry[0] == 0)
                break;
            if (fake_id_offset > 0 && entry[0] >= fake_id_offset) {
                int group_id = entry[0] - fake_id_offset;
                patch_handle_t group = PATCH_NULL;
                if (patchlib_is_valid(groups) &&
                    patchlib_dictionary_get_value(groups, &group_id, &group) &&
                    patchlib_is_valid(group)) {
                    void *args[] = {&guide_type};
                    uint64_t contains = 0;
                    if (patchlib_method_invoke_args(m_group_contains, group, &contains, args))
                        matched = (bool)(contains & 1u);
                    patchlib_free(group);
                }
            } else {
                matched = entry[0] == guide_type;
            }
        }
    }
    patchlib_free(lookup);
    return matched;
}

/* 原版向导循环只扫描到 maxRecipes，补上之后注册的配方。 */
static void collect_guide_postfix(patch_handle_t this, void **args,
                                  void *result,
                                  const patch_method_signature_t *sig_info) {
    (void) this;
    (void) args;
    (void) result;
    (void) sig_info;
    if (!g_guide_scan_beyond_max) return;
    g_guide_scan_beyond_max = false;

    if (!patchlib_is_valid(num_recipes_f) ||
        !patchlib_is_valid(item_type_f) ||
        !patchlib_is_valid(f_guide_quick_lookup))
        return;

    patch_handle_t guide_item = PATCH_NULL;
    if (patchlib_is_valid(guide_item_f))
        patchlib_field_get_value(guide_item_f, PATCH_NULL, &guide_item);
    else
        guide_item = invoke_object_static(m_get_guide_item);
    if (!patchlib_is_valid(guide_item)) return;
    int guide_type = 0;
    patchlib_field_get_value(item_type_f, guide_item, &guide_type);
    patchlib_free(guide_item);
    if (guide_type <= 0) return;

    int total = 0;
    patchlib_field_get_value(num_recipes_f, PATCH_NULL, &total);
    if (total <= g_vanilla_max_recipes) return;

    patch_handle_t available = invoke_object_static(m_get_available_recipe);
    if (!patchlib_is_valid(available)) return;
    const size_t available_len = patchlib_array_length(available);

    int num_available = read_num_available_recipes();

    patch_handle_t recipes = PATCH_NULL;
    patchlib_field_get_value(recipe_f, PATCH_NULL, &recipes);
    patch_handle_t groups = PATCH_NULL;
    int fake_id_offset = 0;
    if (patchlib_is_valid(f_recipe_groups) && patchlib_is_valid(m_group_contains) &&
        patchlib_is_valid(f_group_fake_id_offset)) {
        patchlib_field_get_value(f_recipe_groups, PATCH_NULL, &groups);
        patchlib_field_get_value(f_group_fake_id_offset, PATCH_NULL, &fake_id_offset);
    }
    int added = 0;
    if (patchlib_is_valid(recipes)) {
        for (int i = g_vanilla_max_recipes; i < total; ++i) {
            patch_handle_t recipe = PATCH_NULL;
            if (!patchlib_array_at(recipes, (size_t) i, &recipe) ||
                !patchlib_is_valid(recipe))
                break;

            const bool matched = guide_matches_material(recipe, guide_type, groups, fake_id_offset);
            patchlib_free(recipe);

            if (!matched) continue;
            if ((size_t) num_available >= available_len) break;
            int index = i;
            if (patchlib_array_set(available, (size_t) num_available, &index)) {
                ++num_available;
                ++added;
            }
        }
        patchlib_free(recipes);
    }
    patchlib_free(groups);

    if (added > 0)
        write_num_available_recipes(num_available);
    if (added > 0)
        TEKLOG_DEBUG("recipe: guide >maxRecipes appended %d (total=%d)",
                    added, total);
    patchlib_free(available);
}
#endif

void terraria_recipe_manager_init() {
    tefstd_vector_init(&g_recipe_callback,
                       sizeof(terraria_recipe_manager_addrecipes_t));

    recipe_cls = patchlib_type_get_type("Terraria", "Recipe");
    m_recipe_ctor =
            patchlib_type_get_method_by_param_count(recipe_cls, ".ctor", 0);
    patch_handle_t finalize_recipes =
            patchlib_type_get_method_by_param_count(
                    recipe_cls, "CreateRequiredItemQuickLookups", 0);

    set_ingredients =
            patchlib_type_get_method_by_param_count(recipe_cls, "SetIngredients", 1);
    set_crafting_station = patchlib_type_get_method_by_param_count(
        recipe_cls, "SetCraftingStation", 1);

    add_recipe =
            patchlib_type_get_method_by_param_count(recipe_cls, "AddRecipe", 0);
    if (patchlib_is_valid(add_recipe)) {
        patchlib_install_prepost_hook(add_recipe, recipe_add_prefix, NULL);
        TEKLOG_DEBUG("recipe: hooked Recipe.AddRecipe");
    }

    current_recipe_f = patchlib_type_get_field(recipe_cls, "currentRecipe");
    create_item_f = patchlib_type_get_field(recipe_cls, "createItem");
    f_accepted_groups = patchlib_type_get_field(recipe_cls, "acceptedGroups");
    recipe_groups_cls = patchlib_type_get_type("Terraria.ID", "RecipeGroups");
    patch_handle_t group_cls = patchlib_type_get_type("Terraria", "RecipeGroup");
    if (patchlib_is_valid(group_cls)) {
        m_group_placeholder = patchlib_type_get_method_by_param_count(
                group_cls, "GetPlaceholderItemType", 0);
        m_group_id = patchlib_type_get_method_by_param_count(group_cls, "get_RegisteredId", 0);
        const char *ctor_args[] = {"groupDescriptorKey", "validItems"};
        m_group_ctor = patchlib_type_get_method_by_param_names(group_cls, ".ctor", 2, ctor_args);
        m_group_register = patchlib_type_get_method_by_param_count(group_cls, "Register", 0);
#if defined(__ANDROID__)
        m_group_contains = patchlib_type_get_method_by_param_count(group_cls, "Contains", 1);
        f_recipe_groups = patchlib_type_get_field(group_cls, "recipeGroups");
        f_group_fake_id_offset = patchlib_type_get_field(group_cls, "FakeItemIdOffset");
#endif
        patchlib_free(group_cls);
    }

    max_recipes_f = patchlib_type_get_field(recipe_cls, "maxRecipes");
    num_recipes_f = patchlib_type_get_field(recipe_cls, "numRecipes");

    patch_handle_t item_class = patchlib_type_get_type("Terraria", "Item");
    patch_handle_t item_id_cls = patchlib_type_get_type("Terraria.ID", "ItemID");
    patch_handle_t item_id_sets_cls = patchlib_type_get_inner_type(item_id_cls, "Sets");
    is_a_material_f = patchlib_type_get_field(item_id_sets_cls, "IsAMaterial");

    stack_f = patchlib_type_get_field(item_class, "stack");
    set_defaults =
            patchlib_type_get_method_by_param_count(item_class, "SetDefaults", 2);

    if (patchlib_is_valid(finalize_recipes)) {
        g_finalize_hook_active = patchlib_install_prepost_hook(finalize_recipes,
                add_mod_recipes_prefix, NULL) != PATCH_HOOK_INVALID_ID;
        if (g_finalize_hook_active)
            TEKLOG_DEBUG("recipe: hooked Recipe.CreateRequiredItemQuickLookups");
    } else {
        /* 兜底：找不到收尾方法时退回旧行为（会挤占原版索引，但至少能写入） */
        TEKLOG_DEBUG("recipe: CreateRequiredItemQuickLookups not found, "
                    "fallback to SetupRecipes prefix");
    }

    patch_handle_t setup_recipes = patchlib_type_get_method_by_param_count(
            recipe_cls, "SetupRecipes", 0);
    if (patchlib_is_valid(setup_recipes))
        patchlib_install_prepost_hook(setup_recipes, setup_recipes_prefix,
                                      NULL);

    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    m_condition_local_player = patchlib_type_get_method_by_param_count(main_cls, "get_LocalPlayer", 0);
    recipe_f = patchlib_type_get_field(main_cls, "recipe");
#if __ANDROID__
    available_recipe_f = patchlib_type_get_property(main_cls, "availableRecipe");
#else
    available_recipe_f = patchlib_type_get_field(main_cls, "availableRecipe");
#endif

#if defined(__ANDROID__)
    available_recipe_y_f = patchlib_type_get_field(main_cls, "availableRecipeY");
    if (patchlib_is_valid(available_recipe_f)) {
        m_get_available_recipe =
                patchlib_property_get_get_method(available_recipe_f);
        m_set_available_recipe =
                patchlib_property_get_set_method(available_recipe_f);
    }
    patch_handle_t focus_prop =
            patchlib_type_get_property(main_cls, "focusRecipe");
    if (patchlib_is_valid(focus_prop)) {
        m_get_focus_recipe = patchlib_property_get_get_method(focus_prop);
        patchlib_free(focus_prop);
    }
    patch_handle_t local_player_prop =
            patchlib_type_get_property(main_cls, "LocalPlayer");
    if (patchlib_is_valid(local_player_prop)) {
        m_get_local_player =
                patchlib_property_get_get_method(local_player_prop);
        patchlib_free(local_player_prop);
    }
    patch_handle_t guide_prop =
            patchlib_type_get_property(main_cls, "InGuideCraftMenu");
    if (patchlib_is_valid(guide_prop)) {
        m_get_in_guide_menu = patchlib_property_get_get_method(guide_prop);
        patchlib_free(guide_prop);
    }

    m_collect_items = patchlib_type_get_method(recipe_cls,
                                               "CollectItemsToCraftWithFrom");
    m_meets_tile = patchlib_type_get_method(recipe_cls,
                                            "PlayerMeetsTileRequirements");
    m_meets_env = patchlib_type_get_method(recipe_cls,
                                           "PlayerMeetsEnvironmentConditions");
    {
        const char *names[1] = {"recipe"};
        m_enough_items = patchlib_type_get_method_by_param_names(
                recipe_cls, "CollectedEnoughItemsToCraft", 1, names);
    }
    if (!patchlib_is_valid(m_enough_items))
        m_enough_items = patchlib_type_get_method_by_param_count(
                recipe_cls, "CollectedEnoughItemsToCraft", 1);
    m_add_available = patchlib_type_get_method(recipe_cls,
                                               "AddToAvailableRecipes");
    m_refocus = patchlib_type_get_method(recipe_cls, "TryRefocusingRecipe");

    int vanilla_max = 0;
    patch_handle_t max_field = patchlib_type_get_field(recipe_cls, "maxRecipes");
    if (patchlib_is_valid(max_field)) {
        patchlib_field_get_value(max_field, PATCH_NULL, &vanilla_max);
        patchlib_free(max_field);
    }
    g_vanilla_max_recipes = vanilla_max > 0 ? vanilla_max : 3700;

    patch_handle_t find_recipes = patchlib_type_get_method_by_param_count(
            recipe_cls, "FindRecipes", 1);
    if (patchlib_is_valid(find_recipes) && patchlib_is_valid(m_get_available_recipe) &&
        patchlib_is_valid(m_get_local_player) && patchlib_is_valid(m_collect_items) &&
        patchlib_is_valid(m_meets_tile) && patchlib_is_valid(m_meets_env) &&
        patchlib_is_valid(m_enough_items) && patchlib_is_valid(m_add_available) &&
        patchlib_is_valid(m_refocus)) {
        patchlib_install_prepost_hook(find_recipes, find_recipes_prefix,
                                      find_recipes_postfix);
        TEKLOG_DEBUG("recipe: hooked Recipe.FindRecipes (mobile maxRecipes=%d)",
                    g_vanilla_max_recipes);
    } else {
        TEKLOG_DEBUG("recipe: mobile >maxRecipes fix unavailable (max=%d)",
                    g_vanilla_max_recipes);
    }

    /* 向导补扫：字段与方法解析失败时只跳过补扫，不影响原版行为。 */
    guide_item_f = patchlib_type_get_field(main_cls, "guideItem");
    if (!patchlib_is_valid(guide_item_f)) {
        patch_handle_t guide_item_prop =
                patchlib_type_get_property(main_cls, "guideItem");
        if (patchlib_is_valid(guide_item_prop)) {
            m_get_guide_item =
                    patchlib_property_get_get_method(guide_item_prop);
            patchlib_free(guide_item_prop);
        }
    }
    num_available_f = patchlib_type_get_field(main_cls, "numAvailableRecipes");
    if (!patchlib_is_valid(num_available_f)) {
        patch_handle_t num_available_prop =
                patchlib_type_get_property(main_cls, "numAvailableRecipes");
        if (patchlib_is_valid(num_available_prop)) {
            m_get_num_available =
                    patchlib_property_get_get_method(num_available_prop);
            m_set_num_available =
                    patchlib_property_get_set_method(num_available_prop);
            patchlib_free(num_available_prop);
        }
    }
    item_type_f = patchlib_type_get_field(item_class, "type");
    required_item_f = patchlib_type_get_field(recipe_cls, "requiredItem");
    f_guide_quick_lookup = patchlib_type_get_field(recipe_cls, "requiredItemQuickLookup");
    m_collect_guide = patchlib_type_get_method_by_param_count(
            recipe_cls, "CollectGuideRecipes", 0);
    if (patchlib_is_valid(m_collect_guide) &&
        patchlib_is_valid(m_get_available_recipe) &&
        (patchlib_is_valid(guide_item_f) || patchlib_is_valid(m_get_guide_item)) &&
        patchlib_is_valid(item_type_f) &&
        patchlib_is_valid(f_guide_quick_lookup) &&
        num_available_recipes_available()) {
        patchlib_install_prepost_hook(m_collect_guide, collect_guide_prefix,
                                      collect_guide_postfix);
        TEKLOG_DEBUG("recipe: hooked Recipe.CollectGuideRecipes");
    } else {
        TEKLOG_DEBUG("recipe: mobile guide >maxRecipes scan unavailable");
    }

    /* 合成过滤器与变体刷新补扫（解析失败只跳过对应功能，不影响原版）。 */
    required_tile_f = patchlib_type_get_field(recipe_cls, "requiredTile");
    need_water_f = patchlib_type_get_field(recipe_cls, "needWater");
    need_honey_f = patchlib_type_get_field(recipe_cls, "needHoney");
    need_lava_f = patchlib_type_get_field(recipe_cls, "needLava");
    {
        patch_handle_t allowed_prop = patchlib_type_get_property(
                recipe_cls, "AllowedRequiredTileIdsForFilter");
        if (patchlib_is_valid(allowed_prop)) {
            m_get_allowed_tiles =
                    patchlib_property_get_get_method(allowed_prop);
            patchlib_free(allowed_prop);
        }
    }
    m_refresh = patchlib_type_get_method_by_param_count(item_class, "Refresh", 0);
    {
        patch_handle_t update_variants = patchlib_type_get_method_by_param_count(
                recipe_cls, "UpdateItemVariants", 0);
        if (patchlib_is_valid(update_variants) &&
            patchlib_is_valid(m_refresh) &&
            patchlib_is_valid(create_item_f) &&
            patchlib_is_valid(required_item_f) &&
            patchlib_is_valid(recipe_f)) {
            patchlib_install_prepost_hook(update_variants, NULL,
                                          update_item_variants_postfix);
            TEKLOG_DEBUG("recipe: hooked Recipe.UpdateItemVariants");
        } else {
            TEKLOG_DEBUG("recipe: mobile UpdateItemVariants 补扫不可用");
        }
    }
    {
        patch_handle_t clear_avail = patchlib_type_get_method_by_param_count(
                recipe_cls, "ClearAvailableRecipes", 0);
        if (patchlib_is_valid(clear_avail) &&
            patchlib_is_valid(m_get_available_recipe)) {
            patchlib_install_prepost_hook(clear_avail, NULL,
                                          clear_available_recipes_postfix);
            TEKLOG_DEBUG("recipe: hooked Recipe.ClearAvailableRecipes");
        }
    }
#endif

    patchlib_free(main_cls);
    patchlib_free(item_class);
    patchlib_free(item_id_cls);
    patchlib_free(item_id_sets_cls);
}

patch_handle_t terraria_recipe_manager_get_current_recipe() {
    patch_handle_t r = PATCH_NULL;
    patchlib_field_get_value(current_recipe_f, NULL, &r);
    return r;
}

void terraria_recipe_set_result(int item_id, int stack) {
    patch_handle_t current_recipe = terraria_recipe_manager_get_current_recipe();
    patch_handle_t create_item = PATCH_NULL;
    patchlib_field_get_value(create_item_f, current_recipe, &create_item);

#if __ANDROID__
    ((void (*)(void *, int, void *)) patchlib_method_get_pointer(set_defaults))(
        create_item, item_id, NULL);
#else
    void *args[2] = {&item_id, NULL};
    patchlib_method_invoke_args(set_defaults, create_item, NULL, args);
#endif

    patchlib_field_set_value(stack_f, create_item, &stack);

    patchlib_free(current_recipe);
    patchlib_free(create_item);
}

void terraria_recipe_set_material(const int *materials, const int count) {
    patch_handle_t current_recipe = terraria_recipe_manager_get_current_recipe();
    patch_handle_t int_type = patchlib_get_basic_type(PATCH_INT32);

    const int array_size = count * 2;
    patch_handle_t ingredients =
            patchlib_array_create(array_size, int_type);

    patchlib_array_copy_from_c(ingredients, materials, array_size);

    patch_handle_t is_a_material = PATCH_NULL;
    patchlib_field_get_value(is_a_material_f, NULL, &is_a_material);


    /* 遍历材料，设置 isAMaterial 属性 */
    for (int i = 0; i < count; i++) {
        const int item_id = materials[i * 2];

        static bool material = true;
        patchlib_array_set(is_a_material, item_id, &material);
    }

#if __ANDROID__
    ((void (*)(void *, void *)) patchlib_method_get_pointer(set_ingredients))(
        current_recipe, ingredients);
#else
    void *args[1] = {&ingredients};
    patchlib_method_invoke_args(set_ingredients, current_recipe, NULL, args);
#endif

    patchlib_free(int_type);
    patchlib_free(ingredients);
    patchlib_free(current_recipe);
    patchlib_free(is_a_material);
}


void terraria_recipe_set_station(int tile_id) {
    patch_handle_t current_recipe = terraria_recipe_manager_get_current_recipe();

#if __ANDROID__
    ((void (*)(void *, int)) patchlib_method_get_pointer(set_crafting_station))(
        current_recipe, tile_id);
#else
    void *args[1] = {&tile_id};
    patchlib_method_invoke_args(set_crafting_station, current_recipe, NULL, args);
#endif

    patchlib_free(current_recipe);
}

void terraria_recipe_set_environment(unsigned int flags) {
    static const char *const fields[] = {
        "needWater", "needHoney", "needLava", "needSnowBiome", "needGraveyardBiome",
    };
    patch_handle_t recipe = terraria_recipe_manager_get_current_recipe();
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        if (!(flags & (1u << i)))
            continue;
        patch_handle_t field = patchlib_type_get_field(recipe_cls, fields[i]);
        if (patchlib_is_valid(field)) {
            bool enabled = true;
            patchlib_field_set_value(field, recipe, &enabled);
            patchlib_free(field);
        }
    }
    patchlib_free(recipe);
}

bool terraria_recipe_set_condition(terraria_recipe_condition_t callback, void *user) {
    if (!callback || !user || !patchlib_is_valid(m_condition_local_player))
        return false;
#if defined(__ANDROID__)
    if (!il2cpp_gchandle_new || !il2cpp_gchandle_free)
        return false;
#else
    if (!patchlib_is_valid(m_recipe_reference_equals)) {
        patch_handle_t object = patchlib_type_get_type("System", "Object");
        if (!patchlib_is_valid(object))
            return false;
        m_recipe_reference_equals = patchlib_type_get_method_by_param_count(object, "ReferenceEquals", 2);
        patchlib_free(object);
        if (!patchlib_is_valid(m_recipe_reference_equals))
            return false;
    }
#endif
    if (h_recipe_environment == PATCH_HOOK_INVALID_ID) {
        patch_handle_t method = patchlib_type_get_method_by_param_count(
                recipe_cls, "PlayerMeetsEnvironmentConditions", 2);
        if (patchlib_is_valid(method)) {
            h_recipe_environment = patchlib_install_prepost_hook(method, NULL, recipe_environment_postfix);
            patchlib_free(method);
        }
    }
    if (h_recipe_craft == PATCH_HOOK_INVALID_ID) {
        patch_handle_t requests = patchlib_type_get_type("Terraria.GameContent", "CraftingRequests");
        if (patchlib_is_valid(requests)) {
            patch_handle_t method = patchlib_type_get_method_by_param_count(requests, "CraftItem", 3);
            if (patchlib_is_valid(method)) {
                h_recipe_craft = patchlib_install_prepost_hook(method, recipe_craft_prefix, NULL);
                patchlib_free(method);
            }
            patchlib_free(requests);
        }
    }
    if (h_recipe_environment == PATCH_HOOK_INVALID_ID || h_recipe_craft == PATCH_HOOK_INVALID_ID)
        return false;

    recipe_condition_entry *entry = calloc(1, sizeof(*entry));
    if (!entry)
        return false;
    entry->recipe = terraria_recipe_manager_get_current_recipe();
    if (!patchlib_is_valid(entry->recipe)) {
        free(entry);
        return false;
    }
#if defined(__ANDROID__)
    entry->pin = il2cpp_gchandle_new(entry->recipe, false);
    if (!entry->pin) {
        patchlib_free(entry->recipe);
        free(entry);
        return false;
    }
#endif
#if !defined(__ANDROID__)
    filter_recipe_instance(entry->recipe, true);
#endif
    entry->callback = callback;
    entry->user = user;
    entry->next = g_recipe_conditions;
    g_recipe_conditions = entry;
    return true;
}

void terraria_recipe_remove_condition(void *user) {
    if (user)
        remove_recipe_conditions(user);
}

int terraria_recipe_resolve_vanilla_group(const char *name, int *group_id) {
    /* 必须等原版配方组建好，随后由原版生成材料快查表。 */
    if (!name || !group_id || !g_finalize_hook_active ||
        !patchlib_is_valid(recipe_groups_cls) ||
        !patchlib_is_valid(m_group_placeholder) || !patchlib_is_valid(m_group_id) ||
        !patchlib_is_valid(f_accepted_groups))
        return -1;

    patch_handle_t field = patchlib_type_get_field(recipe_groups_cls, name);
    if (!patchlib_is_valid(field))
        return -1;
    patch_handle_t group = PATCH_NULL;
    patchlib_field_get_value(field, PATCH_NULL, &group);
    patchlib_free(field);
    if (!patchlib_is_valid(group))
        return -1;

    uint64_t raw_id = 0;
    uint64_t raw_item = 0;
    bool resolved = patchlib_method_invoke_args(m_group_id, group, &raw_id, NULL) &&
                    patchlib_method_invoke_args(m_group_placeholder, group, &raw_item, NULL);
    patchlib_free(group);
    const int id = (int32_t)raw_id;
    const int item = (int32_t)raw_item;
    if (!resolved || id < 0 || item <= 0)
        return -1;
    *group_id = id;
    return item;
}

void terraria_recipe_set_groups(const int *groups, int count) {
    if (!groups || count <= 0 || !patchlib_is_valid(f_accepted_groups))
        return;
    patch_handle_t recipe = terraria_recipe_manager_get_current_recipe();
    patch_handle_t accepted = PATCH_NULL;
    patchlib_field_get_value(f_accepted_groups, recipe, &accepted);
    if (patchlib_is_valid(accepted)) {
        const size_t slots = patchlib_array_length(accepted);
        for (size_t i = 0; i < slots; ++i) {
            int id = i < (size_t)count ? groups[i] : -1;
            patchlib_array_set(accepted, i, &id);
        }
        patchlib_free(accepted);
    }
    patchlib_free(recipe);
}

int terraria_recipe_register_group(const char *label_key, const int *items, int count) {
    if (!label_key || !*label_key || !items || count <= 0 || !g_finalize_hook_active ||
        !patchlib_is_valid(m_group_ctor) || !patchlib_is_valid(m_group_register) ||
        !patchlib_is_valid(m_group_id))
        return -1;

    const int item_count = terraria_item_manager_get_count();
    for (int i = 0; i < count; ++i) {
        if (items[i] <= 0 || items[i] >= item_count)
            return -1;
    }

    patch_handle_t int_type = patchlib_get_basic_type(PATCH_INT32);
    patch_handle_t members = patchlib_array_create((size_t)count, int_type);
    patchlib_free(int_type);
#if defined(__ANDROID__)
    /* 构造托管字符串时可能触发 GC，先保住尚未交给游戏的数组。 */
    void *members_pin = members && il2cpp_gchandle_new && il2cpp_gchandle_free
        ? il2cpp_gchandle_new(members, false) : NULL;
#endif
    patch_handle_t label = patchlib_string_create(label_key);
#if defined(__ANDROID__)
    void *label_pin = label && il2cpp_gchandle_new && il2cpp_gchandle_free
        ? il2cpp_gchandle_new(label, false) : NULL;
#endif
    patch_handle_t group = PATCH_NULL;
    int id = -1;
    if (patchlib_is_valid(label) && patchlib_is_valid(members) &&
        patchlib_array_copy_from_c(members, items, (size_t)count)) {
        void *args[] = {&label, &members};
        patch_handle_t registered = PATCH_NULL;
        uint64_t raw_id = 0;
        if (patchlib_constructor_invoke(m_group_ctor, &group, args) &&
            patchlib_method_invoke_args(m_group_register, group, &registered, NULL) &&
            patchlib_method_invoke_args(m_group_id, group, &raw_id, NULL))
            id = (int32_t)raw_id;
        patchlib_free(registered);
    }
#if defined(__ANDROID__)
    if (label_pin)
        il2cpp_gchandle_free(label_pin);
    if (members_pin)
        il2cpp_gchandle_free(members_pin);
#endif
    patchlib_free(group);
    patchlib_free(label);
    patchlib_free(members);
    return id;
}

/* 确保 Main.recipe / Main.availableRecipe 还有空位。
 * 所有 AddRecipe 调用（原版、内核、其他扩展）都会经过这个检查。
 * 桌面端同时抬高 Recipe.maxRecipes；手机端 maxRecipes 是 const 3700，
 * 改不了，数组先撑大避免越界，超出部分由 FindRecipes 的补扫逻辑进菜单。 */
static void ensure_recipe_capacity(void) {
    int num_recipes = 0;
    patchlib_field_get_value(num_recipes_f, PATCH_NULL, &num_recipes);

    patch_handle_t recipe_array = PATCH_NULL;
    patchlib_field_get_value(recipe_f, PATCH_NULL, &recipe_array);
    if (!patchlib_is_valid(recipe_array)) return;

    const int max_recipes = (int) patchlib_array_length(recipe_array);
    if (max_recipes <= 0) return;

#if !defined(__ANDROID__)
    /* 别的扩展可能把 Main.recipe 加长了却没动 Recipe.maxRecipes；
     * 这里同步一次，避免原版/UI 仍按旧上限遍历。 */
    if (patchlib_is_valid(max_recipes_f)) {
        int configured = 0;
        patchlib_field_get_value(max_recipes_f, PATCH_NULL, &configured);
        if (configured < max_recipes) {
            int synced = max_recipes;
            patchlib_field_set_value(max_recipes_f, PATCH_NULL, &synced);
            resize_crafting_ui_recipe_y(synced);
            resize_new_crafting_ui_lookup(synced);
            TEKLOG_DEBUG("recipe: maxRecipes %d -> %d（同步数组长度）", configured,
                        synced);
        }
    }
#endif

    if (num_recipes < max_recipes) return;

    int resize_recipes = max_recipes + 4096;

    /* 手机端 availableRecipe / availableRecipeY 交给 FindRecipes 前缀按需扩容，
     * 这里只扩 Main.recipe；桌面端没有 FindRecipes，必须在这里一起扩。 */
    patch_handle_t available_recipe_array = PATCH_NULL;
#if !defined(__ANDROID__)
    patchlib_field_get_value(available_recipe_f, PATCH_NULL, &available_recipe_array);
#endif

    patch_handle_t new_recipe_obj = PATCH_NULL;
    if (patchlib_is_valid(m_recipe_ctor))
        patchlib_constructor_invoke(m_recipe_ctor, &new_recipe_obj, NULL);
    if (!patchlib_is_valid(new_recipe_obj))
        new_recipe_obj = patchlib_type_new_instance(recipe_cls);
    static int zero = 0;

    if (!patchlib_is_valid(new_recipe_obj)) {
        TEKLOG_ERROR("recipe: 无法创建 Recipe 模板，放弃扩容（保持 %d）",
                     max_recipes);
        if (patchlib_is_valid(available_recipe_array))
            patchlib_free(available_recipe_array);
        return;
    }

    /* ⚠️ 两个平台的 dvalue 语义不一样：
     *   Android: dvalue 指向「值内存」（引用类型就是 &handle）
     *   桌面端 : 引用类型要直接传 GCHandle 本身（&handle 会被当成对象地址，
     *            分配出野对象，随后 GC/SIGSEGV）
     * 之前桌面端传 &new_recipe_obj，所以配方一超过 3700 就崩。 */
#if defined(__ANDROID__)
    void *recipe_fill = &new_recipe_obj;
#else
    void *recipe_fill = (void *) new_recipe_obj;
#endif

    patch_handle_t new_recipe_array =
            patchlib_array_resize(recipe_array, resize_recipes, recipe_fill);
    patch_handle_t new_available_recipe_array = patchlib_is_valid(available_recipe_array)
            ? patchlib_array_resize(available_recipe_array, resize_recipes, &zero)
            : PATCH_NULL;

    patchlib_free(new_recipe_obj);

    patchlib_field_set_value(recipe_f, PATCH_NULL, &new_recipe_array);

#if defined(__ANDROID__)
    if (patchlib_is_valid(new_available_recipe_array))
        ((void (*)(void *)) patchlib_method_get_pointer(
                patchlib_property_get_set_method(available_recipe_f)))(
                new_available_recipe_array);
#else
    patchlib_field_set_value(max_recipes_f, PATCH_NULL, &resize_recipes);
    resize_crafting_ui_recipe_y(resize_recipes);
    resize_new_crafting_ui_lookup(resize_recipes);
    if (patchlib_is_valid(new_available_recipe_array))
        patchlib_field_set_value(available_recipe_f, PATCH_NULL,
                                 &new_available_recipe_array);

    if (patchlib_is_valid(available_recipe_array))
        patchlib_free(available_recipe_array);
    if (patchlib_is_valid(new_recipe_array))
        patchlib_free(new_recipe_array);
    if (patchlib_is_valid(new_available_recipe_array))
        patchlib_free(new_available_recipe_array);
#endif

    TEKLOG_DEBUG("recipe: 扩容到 %d（原 %d，已有 %d）", resize_recipes,
                max_recipes, num_recipes);
}

#if !defined(__ANDROID__)
/* 桌面端 CraftingUI.availableRecipeY 是 new float[Recipe.maxRecipes]。
 * maxRecipes 抬高后必须同步扩容，否则 DrawRecipesList 循环到新上限时
 * 在 i=3700 越界；DrawInventory 每帧抛异常，被 Main.ignoreErrors 吞掉，
 * 表现为背包 / 箱子 / 合成界面全部不显示。 */
static void resize_crafting_ui_recipe_y(const int new_size) {
    static patch_handle_t field = PATCH_NULL;
    if (field == PATCH_NULL) {
        patch_handle_t cls = patchlib_type_get_type("Terraria.UI", "CraftingUI");
        if (patchlib_is_valid(cls)) {
            field = patchlib_type_get_field(cls, "availableRecipeY");
            patchlib_free(cls);
        }
    }
    if (!patchlib_is_valid(field)) return;

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(field, PATCH_NULL, &arr);
    if (!patchlib_is_valid(arr)) return;

    const size_t len = patchlib_array_length(arr);
    if (len < (size_t) new_size) {
        patch_handle_t bigger =
                patchlib_array_resize(arr, (size_t) new_size, NULL);
        if (patchlib_is_valid(bigger)) {
            for (size_t i = len; i < (size_t) new_size; ++i) {
                float y = 65.0f * (float) i;
                patchlib_array_set(bigger, i, &y);
            }
            patchlib_field_set_value(field, PATCH_NULL, &bigger);
            TEKLOG_DEBUG("recipe: CraftingUI.availableRecipeY %zu -> %d", len,
                        new_size);
            patchlib_free(bigger);
        } else {
            TEKLOG_ERROR("recipe: CraftingUI.availableRecipeY resize failed");
        }
    }
    patchlib_free(arr);
}

/* 桌面端「高级合成网格」NewCraftingUI 里还有一份按配方下标索引的表：
 *     private RecipeEntry[] _recipeListLookup;   // Array.Resize(.., Recipe.maxRecipes)
 * 它只在 ResetRecipes()（打开面板 / 切过滤器 / RefreshGrid）时按当时的
 * maxRecipes 重建，而 UpdateContents() 每帧用
 *     int num = Main.availableRecipe[i];  ...  _recipeListLookup[num]
 * 去索引（num 是配方下标，不是可选项下标）。运行期新增配方把上限抬高后，
 * 若网格已经打开过，这张表还停在旧长度，索引 [旧上限, numRecipes) 会
 * IndexOutOfRange，异常被 Main.ignoreErrors 吞掉，表现为合成网格空白/缺项。
 * 新槽保持 null，与 ResetRecipes() 里的 Array.Clear 等价。 */
static void resize_new_crafting_ui_lookup(const int new_size) {
    static patch_handle_t instance_f = PATCH_NULL;
    static patch_handle_t lookup_f = PATCH_NULL;
    static bool resolved = false;

    if (!resolved) {
        resolved = true;
        patch_handle_t cls =
                patchlib_type_get_type("Terraria.GameContent.UI", "NewCraftingUI");
        if (patchlib_is_valid(cls)) {
            instance_f = patchlib_type_get_field(cls, "_instance");
            lookup_f = patchlib_type_get_field(cls, "_recipeListLookup");
            patchlib_free(cls);
        }
    }
    if (!patchlib_is_valid(instance_f) || !patchlib_is_valid(lookup_f)) return;

    /* 面板从未打开过时 _instance 还是 null；等它第一次 Open 时
     * ResetRecipes() 会按新的 maxRecipes 建表，这里不用管。 */
    patch_handle_t instance = PATCH_NULL;
    patchlib_field_get_value(instance_f, PATCH_NULL, &instance);
    if (!patchlib_is_valid(instance)) return;

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(lookup_f, instance, &arr);
    if (patchlib_is_valid(arr)) {
        const size_t len = patchlib_array_length(arr);
        if (len < (size_t) new_size) {
            patch_handle_t bigger =
                    patchlib_array_resize(arr, (size_t) new_size, NULL);
            if (patchlib_is_valid(bigger)) {
                patchlib_field_set_value(lookup_f, instance, &bigger);
                TEKLOG_DEBUG("recipe: NewCraftingUI._recipeListLookup %zu -> %d",
                             len, new_size);
                patchlib_free(bigger);
            } else {
                TEKLOG_ERROR(
                    "recipe: NewCraftingUI._recipeListLookup resize failed");
            }
        }
        patchlib_free(arr);
    }
    patchlib_free(instance);
}
#endif

/* Recipe.AddRecipe() 前置：原版追加时同样保证容量 */
static bool recipe_add_prefix(patch_handle_t this, void **args,
                              const patch_method_signature_t *sig_info,
                              void *result) {
    (void) this;
    (void) args;
    (void) sig_info;
    (void) result;
    ensure_recipe_capacity();
    return false;
}

void terraria_recipe_add() {
    /* 兜底：直接走 invoke 时也保证容量（如果 hook 没被触发） */
    ensure_recipe_capacity();
#if __ANDROID__
    ((void (*)()) patchlib_method_get_pointer(add_recipe))();
#else
    patchlib_method_invoke_args(add_recipe, NULL, NULL, NULL);
#endif
}

void terraria_recipe_manager_register_callback(
    const terraria_recipe_manager_addrecipes_t callback) {
    tefstd_vector_push_back(&g_recipe_callback, &callback);
}

bool terraria_recipe_manager_unregister_callback(
    const terraria_recipe_manager_addrecipes_t callback) {
    if (!callback)
        return false;
    const size_t n = tefstd_vector_size(&g_recipe_callback);
    for (size_t i = 0; i < n; ++i) {
        terraria_recipe_manager_addrecipes_t *p =
            tefstd_vector_at(&g_recipe_callback, i);
        if (p && *p == callback)
            return tefstd_vector_erase(&g_recipe_callback, i, NULL);
    }
    return false;
}
