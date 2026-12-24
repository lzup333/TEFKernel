/* 自定义普通 NPC 的捕捉、微光变形、救援、图鉴、旗帜、智能光标与描边扩展。 */
#include "internal/terraria/content/npc_extra.h"
#include "internal/terraria/content/npc_manager.h"
#include "internal/terraria/content/npc_town.h"
#include "internal/terraria/entity.h"
#include "internal/terraria/save/tef_world_save.h"
#include "internal/log.h"

#include "patchlib/field.h"
#include "terraria/language_manager.h"
#include "patchlib/method.h"
#include "patchlib/property.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/dictionary.h"
#include "patchlib/struct/list.h"
#include "patchlib/struct/string.h"
#include "patchlib/il2cpp_api.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
} extra_entry_t;

static tefstd_vector_t g_entries, g_handles, g_hooks;
static bool g_initialized;
static bool s_world_hooks_installed;
static int s_banner_base = 293, s_banner_total = 293;
static bool s_banner_base_ready;
#ifdef __ANDROID__
static bool s_has_outline;
#endif
static bool s_has_shimmer_texture;
static int s_rescue_chat_slot = -1;
static extra_entry_t *s_rescue_chat_entry;
#if defined(__ANDROID__)
static patch_handle_t g_smart_cand_obj = PATCH_NULL;
#else
static patch_handle_t f_smart_x, f_smart_projectile, f_smart_potion;
#endif

static patch_handle_t npc_cls, f_type, f_active, f_town, f_ai_style;
static patch_handle_t f_friendly, f_homeless, f_damage, f_def_damage, f_net_update;
static patch_handle_t f_catch_item, f_catch_counter, f_release_owner;
static patch_handle_t f_pos, f_width, f_height, f_who;
static patch_handle_t f_life_max, f_main_npcs, f_main_players, f_net_mode;
static patch_handle_t f_npc_catchable;
static patch_handle_t f_player_active, f_player_talk, f_player_who;
static patch_handle_t f_variation, f_npc_textures, f_shimmer_town;
static patch_handle_t f_language_instance, m_active_culture, f_culture_id;
static patch_handle_t f_given_name, f_unique_info, f_world_random, m_random_next;
static patch_handle_t f_shimmer_npc, f_shimmer_item, f_bound_town, f_kills_to_banner;
static patch_handle_t f_my_player, m_get_my_player, f_chat_text, m_set_chat_text, m_get_chat;
static patch_handle_t m_can_release, m_transform_bound, m_captured_item;
static patch_handle_t f_bestiary_tracker, f_kills_tracker, m_register_kill;
static patch_handle_t f_npc_search;
#ifdef __ANDROID__
static patch_handle_t f_hide, f_frame, f_screen_pos, m_screen_pos_get, f_sprite_batch;
static patch_handle_t f_magic_pixel, m_asset_value, m_sb_draw, m_mouse_world;
#endif
static patch_handle_t f_smart_npc, f_smart_genuine;

static patch_handle_t keep(patch_handle_t handle) {
    if (!handle || tefstd_vector_push_back(&g_handles, &handle))
        return handle;
    patchlib_free(handle);
    return PATCH_NULL;
}

static patch_handle_t field(patch_handle_t cls, const char *name) {
    return cls && patchlib_is_valid(cls)
            ? keep(patchlib_type_get_field(cls, name)) : PATCH_NULL;
}

static patch_handle_t method(patch_handle_t cls, const char *name, int count) {
    return cls && patchlib_is_valid(cls)
            ? keep(patchlib_type_get_method_by_param_count(cls, name, count))
            : PATCH_NULL;
}

static void add_hook(patch_handle_t target, prefix_callback_t pre, postfix_callback_t post) {
    if (!patchlib_is_valid(target))
        return;
    patch_hook_id_t id = patchlib_install_prepost_hook(target, pre, post);
    if (id == PATCH_HOOK_INVALID_ID) {
        TEKLOG_WARN("npc extra: hook install failed");
        return;
    }
    tefstd_vector_push_back(&g_hooks, &id);
}

/* 按参数名/个数之外再核对参数类型名，避免同参数数重载误绑。 */
static patch_handle_t method_by_param_type(patch_handle_t cls, const char *name,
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
    return found ? keep(found) : PATCH_NULL;
}

static int read_int(patch_handle_t f, patch_handle_t obj) {
    int v = 0;
    if (patchlib_is_valid(f) && (obj || patchlib_field_is_static(f)))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static bool read_bool(patch_handle_t f, patch_handle_t obj) {
    bool v = false;
    if (patchlib_is_valid(f) && (obj || patchlib_field_is_static(f)))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static patch_handle_t read_obj(patch_handle_t f, patch_handle_t obj) {
    patch_handle_t v = PATCH_NULL;
    if (patchlib_is_valid(f))
        patchlib_field_get_value(f, obj, &v);
    return v;
}

static patch_handle_t static_array(patch_handle_t f) {
    return read_obj(f, PATCH_NULL);
}

static int net_mode(void) {
    return read_int(f_net_mode, PATCH_NULL);
}

static extra_entry_t *find_entry(const terraria_npc_handle_t *npc) {
    if (!npc)
        return NULL;
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->npc == npc)
            return e;
    }
    return NULL;
}

static char *make_credit_id(const terraria_npc_handle_t *npc) {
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

static extra_entry_t *ensure_entry(terraria_npc_handle_t *npc) {
    extra_entry_t *e = find_entry(npc);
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
    e->credit_id = make_credit_id(npc);
    if (!tefstd_vector_push_back(&g_entries, &e)) {
        free(e->credit_id);
        free(e);
        return NULL;
    }
    return e;
}

static void set_int_array_slot(patch_handle_t f, int index, int value) {
    if (index < 0 || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_set(arr, (size_t) index, &value);
    patchlib_free(arr);
}

static void set_bool_array_slot(patch_handle_t f, int index, bool value) {
    if (index < 0 || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_set(arr, (size_t) index, &value);
    patchlib_free(arr);
}

static bool get_bool_array_slot(patch_handle_t f, int index) {
    bool value = false;
    if (index < 0 || !patchlib_is_valid(f))
        return false;
    patch_handle_t arr = static_array(f);
    if (patchlib_is_valid(arr) && (size_t) index < patchlib_array_length(arr))
        patchlib_array_at(arr, (size_t) index, &value);
    patchlib_free(arr);
    return value;
}

static void sync_extra_sets(const extra_entry_t *e) {
    if (!e || e->npc->runtime_id < 0)
        return;
    const int id = e->npc->runtime_id;
    if (f_shimmer_town)
        set_bool_array_slot(f_shimmer_town, id, e->cfg.get_shimmer_texture != NULL);
    if (e->cfg.shimmer_to_npc >= 0)
        set_int_array_slot(f_shimmer_npc, id, e->cfg.shimmer_to_npc);
    if (e->cfg.shimmer_to_item > 0)
        set_int_array_slot(f_shimmer_item, id, e->cfg.shimmer_to_item);
    if (e->cfg.rescue_to_npc > 0)
        set_bool_array_slot(f_bound_town, id, true);
    if (e->cfg.catch_item > 0)
        set_bool_array_slot(f_npc_catchable, id, true);
}

/* 获取 SceneMetrics 实例：PC 是私有静态字段，PE 暴露为同名属性。 */
static patch_handle_t scene_metrics_instance(const char *name) {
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

static void resize_instance_array(patch_handle_t obj, patch_handle_t f, size_t want) {
    if (!patchlib_is_valid(obj) || !patchlib_is_valid(f))
        return;
    patch_handle_t arr = read_obj(f, obj);
    if (patchlib_is_valid(arr) && patchlib_array_length(arr) < want) {
        patch_handle_t bigger = patchlib_array_resize(arr, want, NULL);
        if (patchlib_is_valid(bigger))
            patchlib_field_set_value(f, obj, &bigger);
        patchlib_free(bigger);
    }
    patchlib_free(arr);
}

static void sync_banners(void) {
    patch_handle_t bs = patchlib_type_get_type("Terraria.GameContent", "BannerSystem");
    if (!patchlib_is_valid(bs))
        return;
    static patch_handle_t f_max, f_kill, f_claim, f_new, f_metric_buff;
    static patch_handle_t f_ui_banner, f_ui_squashed;
    if (!f_ui_banner) {
        patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
        if (patchlib_is_valid(main_cls)) {
            f_ui_banner = field(main_cls, "bannerUI");
            patch_handle_t b_type = patchlib_field_get_type_handle(f_ui_banner);
            if (patchlib_is_valid(b_type)) {
                f_ui_squashed = field(b_type, "_squashedItemTypesToShow");
                patchlib_free(b_type);
            }
            patchlib_free(main_cls);
        }
    }
    if (!f_max) {
        f_max = field(bs, "MaxBannerTypes");
        f_kill = field(bs, "killCount");
        f_claim = field(bs, "claimableBanners");
        f_new = field(bs, "newBanner");
    }
    if (!s_banner_base_ready) {
        int max_banners = 0;
        patchlib_field_get_value(f_max, PATCH_NULL, &max_banners);
        if (max_banners > 0)
            s_banner_base = max_banners;
        s_banner_base_ready = true;
    }

    int count = 0;
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->cfg.banner_item > 0 && e->npc->runtime_id >= 0) {
            e->banner_index = s_banner_base + count;
            count++;
            set_int_array_slot(f_kills_to_banner, e->cfg.banner_item,
                               e->cfg.kills_to_banner > 0 ? e->cfg.kills_to_banner : 50);
        } else if (e) {
            e->banner_index = -1;
        }
    }
    s_banner_total = s_banner_base + count;
    const size_t total = (size_t) s_banner_total;

    const patch_handle_t array_fields[3] = {f_kill, f_claim, f_new};
    for (int i = 0; i < 3; ++i) {
        if (!patchlib_is_valid(array_fields[i]))
            continue;
        patch_handle_t arr = static_array(array_fields[i]);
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
        int max_value = s_banner_total;
        patchlib_field_set_value(f_max, PATCH_NULL, &max_value);
        max_attempted = true;
    }

    /* 玩家 HasNPCBannerBuff 按 BannerID 直接索引 NPCBannerBuff，必须同步扩容。 */
    const char *metric_names[2] = {"_playerSceneMetrics", "_cameraSceneMetrics"};
    for (int i = 0; i < 2; ++i) {
        patch_handle_t inst = scene_metrics_instance(metric_names[i]);
        if (patchlib_is_valid(inst)) {
            patch_handle_t cls = (patch_handle_t) il2cpp_object_get_class(inst);
            if (!f_metric_buff)
                f_metric_buff = field(cls, "NPCBannerBuff");
            resize_instance_array(inst, f_metric_buff, total);
        }
        patchlib_free(inst);
    }

    /* PC 旗帜领取面板的显示缓存固定 400 格，超出时需扩容。 */
    patch_handle_t ui = read_obj(f_ui_banner, PATCH_NULL);
    if (patchlib_is_valid(ui) && patchlib_is_valid(f_ui_squashed)) {
        patch_handle_t arr = read_obj(f_ui_squashed, ui);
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
    sync_banners();
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        sync_extra_sets(e);
    }
}

static bool banner_by_index(int banner, extra_entry_t **out) {
    if (banner < s_banner_base || banner >= s_banner_total)
        return false;
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->banner_index == banner) {
            if (out) *out = e;
            return true;
        }
    }
    return false;
}

static bool npc_to_banner_prefix(patch_handle_t self, void **args,
                                 const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    if (!args || !args[0] || !result)
        return false;
    const int type = *(const int *) args[0];
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->banner_index >= 0 && e->npc->runtime_id == type) {
            *(int *) result = e->banner_index;
            return true;
        }
    }
    return false;
}

static bool banner_to_item_prefix(patch_handle_t self, void **args,
                                  const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    extra_entry_t *e = NULL;
    if (!args || !args[0] || !result ||
        !banner_by_index(*(const int *) args[0], &e) || !e)
        return false;
    *(int *) result = e->cfg.banner_item;
    return true;
}

static bool banner_to_npc_prefix(patch_handle_t self, void **args,
                                 const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    extra_entry_t *e = NULL;
    if (!args || !args[0] || !result ||
        !banner_by_index(*(const int *) args[0], &e) || !e)
        return false;
    *(int *) result = e->npc->runtime_id;
    return true;
}

/* 自定义物品作为捕获物时，用原版 DefaultToCapturedCritter 绑定 makeNPC。 */
static void item_set_defaults_postfix(patch_handle_t inst, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) result; (void) sig;
    if (!inst || !args || !args[0] || !patchlib_is_valid(m_captured_item))
        return;
    const int item_type = *(const int *) args[0];
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->cfg.catch_item == item_type && item_type > 0 &&
            e->npc->runtime_id > 0) {
            short npc_type = (short) e->npc->runtime_id;
            void *cargs[] = {&npc_type};
            patchlib_method_invoke_args(m_captured_item, inst, NULL, cargs);
            return;
        }
    }
}

void npc_extra_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance) {
    if (!npc || !patchlib_is_valid(instance))
        return;
    extra_entry_t *e = find_entry(npc);
    sync_extra_sets(e);

    const int type = npc->runtime_id;
    int catch_item = read_int(f_catch_item, instance);
    if (e && e->cfg.catch_item > 0) {
        short value = (short) (e->cfg.catch_item > 32767 ? 32767 : e->cfg.catch_item);
        catch_item = value;
        patchlib_field_set_value(f_catch_item, instance, &value);
    }
    if (catch_item > 0) {
        set_bool_array_slot(f_npc_catchable, type, true);
        bool yes = true;
        int counter = 90;
        patchlib_field_set_value(f_friendly, instance, &yes);
        if (patchlib_is_valid(f_catch_counter))
            patchlib_field_set_value(f_catch_counter, instance, &counter);
    }

    if (e && e->cfg.rescue_to_npc > 0) {
        int zero = 0, style_zero = 0;
        bool yes = true;
        patchlib_field_set_value(f_ai_style, instance, &style_zero);
        patchlib_field_set_value(f_town, instance, &yes);
        patchlib_field_set_value(f_friendly, instance, &yes);
        patchlib_field_set_value(f_homeless, instance, &yes);
        patchlib_field_set_value(f_damage, instance, &zero);
        patchlib_field_set_value(f_def_damage, instance, &zero);
        set_bool_array_slot(f_bound_town, type, true);
    }
}

static void update_catchable_immunity(patch_handle_t inst) {
    if (!patchlib_is_valid(f_catch_item) || !patchlib_is_valid(f_catch_counter) ||
        !patchlib_is_valid(f_release_owner))
        return;
    short catch_item = 0, release_owner = 0;
    patchlib_field_get_value(f_catch_item, inst, &catch_item);
    if (catch_item <= 0)
        return;
    patchlib_field_get_value(f_release_owner, inst, &release_owner);
    int counter = read_int(f_catch_counter, inst);
    if (release_owner != 255)
        counter = 0;
    bool old_friendly = read_bool(f_friendly, inst);
    bool friendly = counter > 0;
    if (counter > 0)
        counter--;
    patchlib_field_set_value(f_catch_counter, inst, &counter);
    if (friendly != old_friendly) {
        patchlib_field_set_value(f_friendly, inst, &friendly);
        if (patchlib_is_valid(f_net_update)) {
            bool yes = true;
            patchlib_field_set_value(f_net_update, inst, &yes);
        }
    }
}

static int local_player_index(void) {
    if (f_my_player)
        return read_int(f_my_player, PATCH_NULL);
    int local = -1;
    if (m_get_my_player)
        patchlib_method_invoke_args(m_get_my_player, PATCH_NULL, &local, NULL);
    return local;
}

/* 变形后刷新发起救援的玩家的本地对话。 */
static void refresh_rescue_chat(extra_entry_t *entry, patch_handle_t npc, int player_index) {
    if (local_player_index() != player_index || !m_get_chat)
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
            getter = method(keep(patchlib_type_get_type("Terraria.Localization", "LocalizedText")), "get_Value", 0);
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
        patchlib_method_invoke_args(m_get_chat, npc, &text, NULL);
    if (text) {
        if (f_chat_text)
            patchlib_field_set_value(f_chat_text, PATCH_NULL, &text);
        else if (m_set_chat_text) {
            void *args[] = {&text};
            patchlib_method_invoke_args(m_set_chat_text, PATCH_NULL, NULL, args);
        }
    }
    patchlib_free(text);
}

static bool rescue_bound_npc(extra_entry_t *entry, patch_handle_t npc, int player) {
    if (!entry || entry->cfg.rescue_to_npc <= 0 || net_mode() == 1 ||
        (entry->cfg.rescue_once && entry->rescued) || !m_transform_bound)
        return false;

    int target = entry->cfg.rescue_to_npc;
    void *args[] = {&player, &target};
    patchlib_method_invoke_args(m_transform_bound, npc, NULL, args);
    if (read_int(f_type, npc) != target) {
        TEKLOG_WARN("npc rescue: slot %d did not transform to type %d",
                    read_int(f_who, npc), target);
        return false;
    }
    if (entry->cfg.rescue_once)
        entry->rescued = true;
    return true;
}

static void rescue_talk_postfix(patch_handle_t player, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void)result;
    (void)sig;
    if (!player || !args || !args[0])
        return;
    const int index = f_player_who ? read_int(f_player_who, player) : -1;
    if (index < 0 || index >= 255)
        return;
    const bool local = local_player_index() == index;
    const bool client = net_mode() == 1;
    /* 本地原版会在 SetTalkNPC 返回后写入初始台词，由 AI 在变形后刷新。 */
    if ((client && !local) || (!client && local))
        return;
    const int slot = *(int *)args[0];
    if (local && slot != s_rescue_chat_slot) {
        s_rescue_chat_entry = NULL;
        s_rescue_chat_slot = -1;
    }
    if (slot < 0)
        return;
    patch_handle_t npcs = read_obj(f_main_npcs, PATCH_NULL);
    patch_handle_t npc = PATCH_NULL;
    if (npcs && (size_t)slot < patchlib_array_length(npcs))
        patchlib_array_at(npcs, (size_t)slot, &npc);
    if (npc && read_bool(f_active, npc)) {
        const int type = read_int(f_type, npc);
        extra_entry_t *entry = find_entry(terraria_npc_manager_get_npc(type));
        if (client) {
            /* 原版先同步 NPC 变形，再回发该救援者的对话目标。 */
            if (s_rescue_chat_entry && type == s_rescue_chat_entry->cfg.rescue_to_npc) {
                refresh_rescue_chat(s_rescue_chat_entry, npc, index);
                s_rescue_chat_entry = NULL;
                s_rescue_chat_slot = -1;
            } else if (entry && entry->cfg.rescue_to_npc > 0) {
                s_rescue_chat_entry = entry;
                s_rescue_chat_slot = slot;
            }
        } else {
            rescue_bound_npc(entry, npc, index);
        }
    }
    patchlib_free(npc);
    patchlib_free(npcs);
}

void npc_extra_ai_post(terraria_npc_handle_t *npc, patch_handle_t instance) {
    if (!npc || !patchlib_is_valid(instance))
        return;
    extra_entry_t *e = find_entry(npc);
    if (!e)
        return;
    update_catchable_immunity(instance);

    if (e->cfg.rescue_to_npc <= 0 || net_mode() == 1 ||
        (e->cfg.rescue_once && e->rescued) || !patchlib_is_valid(m_transform_bound))
        return;
    const int who = read_int(f_who, instance);
    if (who < 0)
        return;
    patch_handle_t players = read_obj(f_main_players, PATCH_NULL);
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
        const bool active = read_bool(f_player_active, p);
        const int talk = read_int(f_player_talk, p);
        patchlib_free(p);
        if (active && talk == who) {
            if (rescue_bound_npc(e, instance, i))
                refresh_rescue_chat(e, instance, i);
            break;
        }
    }
    patchlib_free(players);
}

bool npc_extra_spawn_allowed(const terraria_npc_handle_t *npc) {
    extra_entry_t *e = find_entry(npc);
    if (!e || e->cfg.rescue_to_npc <= 0)
        return true;
    return !e->cfg.rescue_once || !e->rescued;
}

bool terraria_npc_manager_is_npc_rescued(int runtime_id) {
    extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(runtime_id));
    return e && e->rescued;
}

static bool release_npc_prefix(patch_handle_t self, void **args,
                               const patch_method_signature_t *sig, void *result) {
    (void) self; (void) sig;
    if (!args || !args[0] || !args[1] || !args[2] || !args[4] || !result)
        return false;
    const int type = *(const int *) args[2];
    if (type < terraria_npc_id_get_count() || !terraria_npc_manager_get_npc(type))
        return false;
    if (net_mode() == 1)
        return false; /* 客机分支原版只发消息 71，保留原样 */

    bool allowed = get_bool_array_slot(f_npc_catchable, type);
    if (allowed && patchlib_is_valid(m_can_release)) {
        int who = *(const int *) args[4];
        void *cargs[] = {&who};
        patchlib_method_invoke_args(m_can_release, PATCH_NULL, &allowed, cargs);
    }
    int slot = -1;
    if (allowed) {
        const float x = (float) *(const int *) args[0];
        const float y = (float) *(const int *) args[1];
        slot = terraria_npc_manager_spawn(type, x, y);
        if (slot >= 0) {
            patch_handle_t npcs = read_obj(f_main_npcs, PATCH_NULL);
            patch_handle_t spawned = PATCH_NULL;
            if (patchlib_is_valid(npcs) && (size_t) slot < patchlib_array_length(npcs))
                patchlib_array_at(npcs, (size_t) slot, &spawned);
            if (patchlib_is_valid(spawned)) {
                short owner = (short) *(const int *) args[4];
                if (patchlib_is_valid(f_release_owner))
                    patchlib_field_set_value(f_release_owner, spawned, &owner);
                bool yes = true;
                patchlib_field_set_value(f_net_update, spawned, &yes);
            }
            patchlib_free(spawned);
            patchlib_free(npcs);
        }
    }
    *(int *) result = slot;
    return true;
}

#if defined(__ANDROID__)
static void loot_postfix(patch_handle_t inst, void **args, void *result,
                         const patch_method_signature_t *sig) {
    (void) args; (void) result; (void) sig;
    /* PE 的原版 NPCLoot 会跳过自定义类型的图鉴统计。 */
    if (!inst || net_mode() == 1)
        return;
    const int type = read_int(f_type, inst);
    if (type < terraria_npc_id_get_count())
        return;
    if (patchlib_is_valid(m_register_kill) && patchlib_is_valid(f_bestiary_tracker) &&
        patchlib_is_valid(f_kills_tracker)) {
        patch_handle_t tracker = read_obj(f_bestiary_tracker, PATCH_NULL);
        patch_handle_t kills = read_obj(f_kills_tracker, tracker);
        if (patchlib_is_valid(kills)) {
            void *rargs[] = {&inst};
            patchlib_method_invoke_args(m_register_kill, kills, NULL, rargs);
        }
        patchlib_free(kills);
        patchlib_free(tracker);
    }
}
#endif

/* ---------------- 图鉴样本、credit、条目与掉落展示 ---------------- */

static bool s_samples_ready = false;

static patch_handle_t dict_type_handle(patch_handle_t f) {
    return patchlib_field_get_type_handle(f); /* 调用方负责 patchlib_free */
}

static bool set_dict_kv(patch_handle_t field_h, void *key, void *value) {
    if (!patchlib_is_valid(field_h))
        return false;
    patch_handle_t dict = read_obj(field_h, PATCH_NULL);
    patch_handle_t dt = dict_type_handle(field_h);
    const bool ok = patchlib_dictionary_set_value_typed(dict, dt, key, value);
    patchlib_free(dict);
    patchlib_free(dt);
    return ok;
}

static void populate_content_samples_now(void) {
    if (s_samples_ready)
        return;
    patch_handle_t cs = patchlib_type_get_type("Terraria.ID", "ContentSamples");
    patch_handle_t npc_id_type = patchlib_type_get_type("Terraria.ID", "NPCID");
    if (!patchlib_is_valid(cs)) {
        patchlib_free(cs);
        patchlib_free(npc_id_type);
        return;
    }
    patch_handle_t f_npcs = field(cs, "NpcsByNetId");
    patch_handle_t f_p_by_id = field(cs, "NpcPersistentIdsByNetIds");
    patch_handle_t f_credit = field(cs, "NpcBestiaryCreditIdsByNpcNetIds");
    patch_handle_t f_rev = field(cs, "NpcNetIdsByPersistentIds");
    patch_handle_t f_stars = field(cs, "NpcBestiaryRarityStars");
    patch_handle_t m_stars = method(cs, "GetNPCBestiaryRarityStarsCount", 1);
    patch_handle_t ctor = method(npc_cls, ".ctor", 0);
    patch_handle_t m_defaults = method(npc_cls, "SetDefaults", 2);

    patch_handle_t search = read_obj(f_npc_search, PATCH_NULL);
    patch_handle_t search_cls = patchlib_is_valid(search)
            ? (patch_handle_t) il2cpp_object_get_class(search) : PATCH_NULL;
    patch_handle_t m_contains = search_cls
            ? patchlib_type_get_method_by_param_count(search_cls, "ContainsId", 1)
            : PATCH_NULL;
    patch_handle_t m_add = search_cls
            ? patchlib_type_get_method_by_param_count(search_cls, "Add", 2)
            : PATCH_NULL;
    s_samples_ready = true;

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
        extra_entry_t *e = ensure_entry(h);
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
            patchlib_field_set_value(f_type, sample, &id);
            patch_handle_t f_net_id = patchlib_type_get_field(npc_cls, "netID");
            if (patchlib_is_valid(f_net_id)) {
                patchlib_field_set_value(f_net_id, sample, &id);
                patchlib_free(f_net_id);
            }
            if (h->npc_ops.set_defaults)
                h->npc_ops.set_defaults(h, sample);
            npc_town_apply_defaults(h, sample);
            npc_extra_apply_defaults(h, sample);
        }

        bool is_town = read_bool(f_town, sample);
        const int life_max = read_int(f_life_max, sample);
        const int damage = read_int(f_damage, sample);
        e->auto_kind = is_town ? 3 : ((life_max <= 5 && damage == 0) ? 2 : 1);

        int stars = 0;
        if (patchlib_is_valid(m_stars)) {
            void *sargs[] = {&sample};
            patchlib_method_invoke_args(m_stars, PATCH_NULL, &stars, sargs);
        }
        if (stars < 1 || stars > 5) {
            static patch_handle_t f_rarity = PATCH_NULL;
            if (!f_rarity)
                f_rarity = keep(patchlib_type_get_field(npc_cls, "rarity"));
            stars = 1 + read_int(f_rarity, sample);
            if (stars < 1) stars = 1;
            if (stars > 5) stars = 5;
        }
        if (e->cfg.bestiary_stars >= 1 && e->cfg.bestiary_stars <= 5)
            stars = e->cfg.bestiary_stars;

        patch_handle_t credit_str = patchlib_string_create(e->credit_id);
        if (patchlib_is_valid(credit_str)) {
            set_dict_kv(f_npcs, &id, &sample);
            set_dict_kv(f_p_by_id, &id, &credit_str);
            set_dict_kv(f_credit, &id, &credit_str);
            set_dict_kv(f_rev, &credit_str, &id);
            set_dict_kv(f_stars, &id, &stars);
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
    TEKLOG_INFO("npc bestiary: registered %d custom samples into ContentSamples", added);
}

static int list_count(patch_handle_t list) {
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

static patch_handle_t find_spawn_tag(tefstd_vector_t *groups, const char *name) {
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
        patch_handle_t elem = read_obj(f, PATCH_NULL);
        patchlib_free(f);
        if (patchlib_is_valid(elem))
            return elem;
        patchlib_free(elem);
    }
    return PATCH_NULL;
}

static bool bestiary_populate_prefix(patch_handle_t populator, void **args,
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
    populate_content_samples_now();
    return false;
}

static void bestiary_populate_postfix(patch_handle_t populator, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) populator; (void) result; (void) sig;
    if (!args || !args[0])
        return;
    patch_handle_t db = *(patch_handle_t *) args[0];
    if (!patchlib_is_valid(db))
        return;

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

    patch_handle_t m_find = method(db_cls, "FindEntryByNPCID", 1);
    patch_handle_t m_register = method_by_param_type(db_cls, "Register", 1, 0, "BestiaryEntry");
    patch_handle_t m_info = method(be_cls, "get_Info", 0);
    patch_handle_t f_ui_provider = field(be_cls, "UIInfoProvider");
    patch_handle_t f_entries = field(db_cls, "_entries");
    patch_handle_t f_by_id = field(db_cls, "_byNpcId");
    patch_handle_t m_enemy = method(be_cls, "Enemy", 1);
    patch_handle_t m_critter = method(be_cls, "Critter", 1);
    patch_handle_t m_town = method(be_cls, "TownNPC", 1);
    patch_handle_t ctor_prov = method(prov_cls, ".ctor", 2);
    patch_handle_t ctor_flavor = method(flavor_cls, ".ctor", 1);
    patch_handle_t ctor_catch = method(catch_elem_cls, ".ctor", 1);

    patch_handle_t entries_list = read_obj(f_entries, db);
    patch_handle_t by_id = read_obj(f_by_id, db);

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
        extra_entry_t *e = ensure_entry(h);
        if (!e || !e->credit_id)
            continue;

        /* 清掉自动循环可能已添加的同 id 条目（排除、显式 kind 覆盖或重建时统一处理）。 */
        patch_handle_t existing = PATCH_NULL;
        void *fargs[] = {&id};
        if (patchlib_method_invoke_args(m_find, db, &existing, fargs) &&
            patchlib_is_valid(existing)) {
            patch_handle_t info = PATCH_NULL;
            if (patchlib_method_invoke_args(m_info, existing, &info, NULL) &&
                list_count(info) > 0) {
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
                patch_handle_t tag = find_spawn_tag(&groups, e->cfg.bestiary_tags[t]);
                if (tag) {
                    patchlib_list_add(info, &tag);
                    patchlib_free(tag);
                } else {
                    TEKLOG_WARN("npc bestiary: unknown spawn tag %s on %s",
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
    TEKLOG_INFO("npc bestiary: registered %d custom entries into BestiaryDB", registered);
}

static void bestiary_merge_postfix(patch_handle_t db, void **args, void *result,
                                   const patch_method_signature_t *sig) {
    (void) args; (void) result; (void) sig;
    if (!patchlib_is_valid(db))
        return;
    bool any_drops = false;
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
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
    patch_handle_t m_extract = method(db_cls, "ExtractDropsForNPC", 2);
    patch_handle_t m_reg = method(idb_cls, "RegisterToNPC", 2);
    patch_handle_t ctor_db = method(idb_cls, ".ctor", 0);
    patch_handle_t ctor_drop = method(drop_cls, ".ctor", 5);
    patch_handle_t temp_db = PATCH_NULL;

    if (patchlib_is_valid(ctor_db) && patchlib_is_valid(ctor_drop) &&
        patchlib_is_valid(m_reg) && patchlib_is_valid(m_extract))
        patchlib_constructor_invoke(ctor_db, &temp_db, NULL);

    if (patchlib_is_valid(temp_db)) {
        for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
            extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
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

static void npc_smart_candidate_postfix(patch_handle_t provider, void **args,
                                        void *result, const patch_method_signature_t *sig) {
    (void)sig;
#if defined(__ANDROID__)
    if (!provider || !args || !args[0] || !args[1] || !result)
        return;
#else
    (void)provider;
    (void)result;
    /* 桌面 Hook 的 out 引用写回不可靠，等原版完成查询后再补候选。 */
    if (!args || !args[0] || !f_smart_npc || !f_smart_genuine || !f_smart_x ||
        read_int(f_smart_npc, PATCH_NULL) >= 0 || read_int(f_smart_x, PATCH_NULL) >= 0 ||
        (f_smart_projectile && read_int(f_smart_projectile, PATCH_NULL) >= 0) ||
        (f_smart_potion && read_bool(f_smart_potion, PATCH_NULL)))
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
        f_full = field(st_cls, "FullInteraction");
        f_demand = field(st_cls, "DemandOnlyZeroDistanceTargets");
        f_mousevec = field(st_cls, "mousevec");
        f_s_player = field(st_cls, "player");
        patchlib_free(st_cls);
    }
    if (patchlib_is_valid(f_full) && !read_bool(f_full, settings))
        return;

    mouse[0] = mouse[1] = 0.0f;
    if (patchlib_is_valid(f_mousevec))
        patchlib_field_get_value(f_mousevec, settings, mouse);
    player = read_obj(f_s_player, settings);
    demand_zero = read_bool(f_demand, settings);
#endif
    if (!patchlib_is_valid(player))
        return;
    float p_pos[2] = {0.0f, 0.0f};
    int p_w = 0, p_h = 0;
    patchlib_field_get_value(f_pos, player, p_pos);
    patchlib_field_get_value(f_width, player, &p_w);
    patchlib_field_get_value(f_height, player, &p_h);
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

    patch_handle_t npcs = read_obj(f_main_npcs, PATCH_NULL);
    const size_t count = patchlib_array_length(npcs);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t npc = PATCH_NULL;
        if (!patchlib_array_at(npcs, i, &npc) || !patchlib_is_valid(npc)) {
            patchlib_free(npc);
            continue;
        }
        extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(read_int(f_type, npc)));
        if (!e || (!e->cfg.interactable && e->cfg.rescue_to_npc <= 0) ||
            !read_bool(f_active, npc)) {
            patchlib_free(npc);
            continue;
        }
        float np[2] = {0.0f, 0.0f};
        int nw = 0, nh = 0;
        patchlib_field_get_value(f_pos, npc, np);
        patchlib_field_get_value(f_width, npc, &nw);
        patchlib_field_get_value(f_height, npc, &nh);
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
            m_dist_get = method(cls, "get_DistanceFromCursor", 0);
        }
        float vanilla_dist = 0.0f;
        if (patchlib_is_valid(m_dist_get) &&
            patchlib_method_invoke_args(m_dist_get, *out_slot, &vanilla_dist, NULL) &&
            vanilla_dist <= best_dist)
            return;
    }

    if (!patchlib_is_valid(g_smart_cand_obj)) {
        patch_handle_t prov_cls = (patch_handle_t) il2cpp_object_get_class(provider);
        patch_handle_t f_cand = patchlib_type_get_field(prov_cls, "_candidate");
        if (patchlib_is_valid(f_cand)) {
            patchlib_field_get_value(f_cand, provider, &g_smart_cand_obj);
            if (patchlib_is_valid(g_smart_cand_obj))
                keep(g_smart_cand_obj); /* 常驻：写回桌面 out 槽的 GCHandle 必须一直有效 */
            patchlib_free(f_cand);
        }
        patch_handle_t cand_cls = patchlib_is_valid(g_smart_cand_obj)
                ? (patch_handle_t) il2cpp_object_get_class(g_smart_cand_obj) : PATCH_NULL;
        m_reuse = cand_cls ? method(cand_cls, "Reuse", 3) : PATCH_NULL;
    }
    if (!patchlib_is_valid(g_smart_cand_obj) || !patchlib_is_valid(m_reuse))
        return;

    void *rargs[3] = {&best_index, &best_dist, &best_centre};
    if (!patchlib_method_invoke_args(m_reuse, g_smart_cand_obj, NULL, rargs))
        return;
    *out_slot = g_smart_cand_obj;
    *(bool *) result = true;
#else
    bool genuine = true;
    patchlib_field_set_value(f_smart_npc, PATCH_NULL, &best_index);
    patchlib_field_set_value(f_smart_genuine, PATCH_NULL, &genuine);
#endif
}

#ifdef __ANDROID__
static void draw_npcs_outline_postfix(patch_handle_t main_inst, void **args, void *result,
                                      const patch_method_signature_t *sig) {
    (void) main_inst; (void) result; (void) sig;
    if (!s_has_outline || !args || !args[0] || *(const bool *) args[0])
        return; /* 只在非 behindTiles 层画一次 */

    static patch_handle_t g_magic_tex = PATCH_NULL;
    if (!patchlib_is_valid(m_sb_draw) || !patchlib_is_valid(f_magic_pixel))
        return;
    if (!patchlib_is_valid(g_magic_tex) && patchlib_is_valid(m_asset_value)) {
        patch_handle_t asset = read_obj(f_magic_pixel, PATCH_NULL);
        if (patchlib_is_valid(asset))
            patchlib_method_invoke_args(m_asset_value, asset, &g_magic_tex, NULL);
        patchlib_free(asset);
        if (patchlib_is_valid(g_magic_tex))
            keep(g_magic_tex);
    }
    if (!patchlib_is_valid(g_magic_tex))
        return;

    patch_handle_t sb = read_obj(f_sprite_batch, PATCH_NULL);
    if (!patchlib_is_valid(sb)) {
        patchlib_free(sb);
        return;
    }
    float screen[2] = {0.0f, 0.0f}, mouse[2] = {0.0f, 0.0f};
    if (patchlib_is_valid(f_screen_pos))
        patchlib_field_get_value(f_screen_pos, PATCH_NULL, screen);
    else if (patchlib_is_valid(m_screen_pos_get))
        patchlib_method_invoke_args(m_screen_pos_get, PATCH_NULL, screen, NULL);
    if (patchlib_is_valid(m_mouse_world))
        patchlib_method_invoke_args(m_mouse_world, PATCH_NULL, mouse, NULL);

    int smart_index = read_int(f_smart_npc, PATCH_NULL);
    bool smart_genuine = read_bool(f_smart_genuine, PATCH_NULL);
    patch_handle_t npcs = read_obj(f_main_npcs, PATCH_NULL);
    const size_t count = patchlib_array_length(npcs);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t npc = PATCH_NULL;
        if (!patchlib_array_at(npcs, i, &npc) || !patchlib_is_valid(npc) ||
            !read_bool(f_active, npc)) {
            patchlib_free(npc);
            continue;
        }
        extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(read_int(f_type, npc)));
        if (!e || !e->cfg.outline || (patchlib_is_valid(f_hide) && read_bool(f_hide, npc))) {
            patchlib_free(npc);
            continue;
        }
        float np[2] = {0.0f, 0.0f};
        int nw = 0, nh = 0;
        patchlib_field_get_value(f_pos, npc, np);
        patchlib_field_get_value(f_width, npc, &nw);
        patchlib_field_get_value(f_height, npc, &nh);
        const bool hovered = mouse[0] >= np[0] - 4.0f && mouse[0] <= np[0] + nw + 4.0f &&
                             mouse[1] >= np[1] - 4.0f && mouse[1] <= np[1] + nh + 4.0f;
        const bool selected = smart_genuine && smart_index == (int) i;
        if (e->cfg.get_outline_texture ? !selected :
            (!e->cfg.outline_always && !hovered && !selected)) {
            patchlib_free(npc);
            continue;
        }

        uint8_t alpha = e->cfg.outline_a ? e->cfg.outline_a : 220;
        uint8_t col[4] = {alpha, e->cfg.outline_b, e->cfg.outline_g, e->cfg.outline_r};
        const int x = (int) floorf(np[0] - screen[0]);
        const int y = (int) floorf(np[1] - screen[1]);
        if (e->cfg.get_outline_texture) {
            if (!e->outline_frames) {
                const int frames = e->npc->frames > 0 ? e->npc->frames : 1;
                e->outline_frames = calloc((size_t)frames, sizeof(*e->outline_frames));
                if (e->outline_frames)
                    e->outline_frame_count = frames;
            }
            int frame[4] = {0};
            if (f_frame)
                patchlib_field_get_value(f_frame, npc, frame);
            const int index = frame[3] > 0 && frame[1] >= 0 ? frame[1] / frame[3] : 0;
            if (index < e->outline_frame_count) {
                outline_frame_t *outline = &e->outline_frames[index];
                if (!outline->tried && m_asset_value) {
                    outline->tried = true;
                    patch_handle_t asset = e->cfg.get_outline_texture(e->npc, index);
                    if (asset)
                        patchlib_method_invoke_args(m_asset_value, asset, &outline->texture, NULL);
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
                    patchlib_method_invoke_args(m_sb_draw, sb, NULL, draw);
                }
            }
            patchlib_free(npc);
            continue;
        }
        const int bars[4][4] = {
            {x - 2, y - 2, nw + 4, 2}, {x - 2, y + nh, nw + 4, 2},
            {x - 2, y, 2, nh}, {x + nw, y, 2, nh},
        };
        for (int b = 0; b < 4; ++b) {
            int rect[4] = {bars[b][0], bars[b][1], bars[b][2], bars[b][3]};
            void *dargs[3] = {&g_magic_tex, rect, col};
            patchlib_method_invoke_args(m_sb_draw, sb, NULL, dargs);
        }
        patchlib_free(npc);
    }
    patchlib_free(npcs);
    patchlib_free(sb);
}
#endif

static void load_rescued_from_companion(void) {
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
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
                    extra_entry_t *e = find_entry(
                            terraria_npc_manager_find_npc(loader, mod, name));
                    if (e && e->cfg.rescue_to_npc > 0)
                        e->rescued = true;
                }
            }
        }
    }
    tef_save_file_close(&f);
}

static void load_chests_postfix(patch_handle_t self, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void) self; (void) args; (void) result; (void) sig;
    load_rescued_from_companion();
}

static void clear_world_postfix(patch_handle_t self, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void) self; (void) args; (void) result; (void) sig;
    s_rescue_chat_entry = NULL;
    s_rescue_chat_slot = -1;
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e)
            e->rescued = false;
    }
}

void npc_extra_write_rescued_seg(tef_save_wbuf_t *seg) {
    if (!seg)
        return;
    const size_t arr = tef_save_wb_begin_array(seg, RESCUE_ARRAY);
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        const extra_entry_t *e = *(const extra_entry_t *const *) tefstd_vector_at(&g_entries, i);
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

static int town_name_culture(void) {
    patch_handle_t manager = read_obj(f_language_instance, PATCH_NULL);
    patch_handle_t culture = PATCH_NULL;
    if (manager && m_active_culture)
        patchlib_method_invoke_args(m_active_culture, manager, &culture, NULL);
    const int id = read_int(f_culture_id, culture);
    patchlib_free(culture);
    patchlib_free(manager);
    return id;
}

static const terraria_npc_name_pool_t *town_name_pool(const extra_entry_t *entry) {
    const size_t count = entry->cfg.town_name_pool_count;
    if (!count)
        return NULL;
    const terraria_npc_name_pool_t *pools = entry->cfg.town_name_pools;
    if (count == 1 && pools[0].culture == 0)
        return &pools[0];

    const int culture = town_name_culture();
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
static void town_name_postfix(patch_handle_t instance, void **args, void *result,
                              const patch_method_signature_t *sig) {
    (void)instance;
    (void)result;
    (void)sig;
    if (net_mode() == 1 || !args || !args[0] || !args[1] || !f_given_name || !m_random_next)
        return;
    extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(*(int *)args[0]));
    const terraria_npc_name_pool_t *pool = e ? town_name_pool(e) : NULL;
    if (!pool || !pool->count)
        return;

    const int slot = *(int *)args[1];
    patch_handle_t npcs = static_array(f_main_npcs);
    patch_handle_t npc = PATCH_NULL;
    if (npcs && slot >= 0 && (size_t)slot < patchlib_array_length(npcs))
        patchlib_array_at(npcs, (size_t)slot, &npc);
    if (npc && read_bool(f_town, npc)) {
        int count = (int)pool->count, index = 0;
        void *random_args[] = {&count};
        patch_handle_t random = read_obj(f_world_random, PATCH_NULL);
        if (random && patchlib_method_invoke_args(m_random_next, random, &index, random_args) &&
            index >= 0 && index < count) {
            patch_handle_t name = patchlib_string_create(pool->names[index]);
            if (name) {
                patchlib_field_set_value(f_given_name, npc, &name);
                if (f_unique_info) {
                    bool dirty = true;
                    patchlib_field_set_value(f_unique_info, npc, &dirty);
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
static bool town_texture_prefix(patch_handle_t instance, void **args,
                                const patch_method_signature_t *sig, void *result) {
    (void)instance;
    (void)sig;
    (void)result;
    if (!s_has_shimmer_texture || !args || !args[1] || !f_variation)
        return false;
    patch_handle_t npc = *(patch_handle_t *)args[1];
    const int type = read_int(f_type, npc);
    extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(type));
    if (!e || !e->cfg.get_shimmer_texture)
        return false;

    const bool shimmer = read_int(f_variation, npc) == 1;
    if (!shimmer)
        return false;
    patch_handle_t textures = static_array(f_npc_textures);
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
static void town_texture_postfix(patch_handle_t instance, void **args, void *result,
                                 const patch_method_signature_t *sig) {
    (void)instance;
    (void)result;
    (void)sig;
    if (!s_has_shimmer_texture || !args || !args[1] || !f_variation)
        return;
    patch_handle_t npc = *(patch_handle_t *)args[1];
    if (read_int(f_variation, npc) != 1)
        return;

    const int type = read_int(f_type, npc);
    extra_entry_t *e = find_entry(terraria_npc_manager_get_npc(type));
    if (!e || !e->normal_texture || !e->shimmer_texture)
        return;

    patch_handle_t textures = static_array(f_npc_textures);
    if (textures && (size_t)type < patchlib_array_length(textures))
        patchlib_array_set(textures, (size_t)type, &e->normal_texture);
    patchlib_free(textures);
}

static void free_town_textures(extra_entry_t *e) {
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
    extra_entry_t *e = ensure_entry(npc);
    if (!e)
        return false;
    e->cfg = *config;
    if (e->cfg.shimmer_to_item < 0)
        e->cfg.shimmer_to_item = -1;
#ifdef __ANDROID__
    if (e->cfg.outline)
        s_has_outline = true;
#endif

    if (e->cfg.get_shimmer_texture)
        s_has_shimmer_texture = true;
    sync_extra_sets(e);
    sync_banners();
    return true;
}

void npc_extra_forget(terraria_npc_handle_t *npc) {
    if (s_rescue_chat_entry && s_rescue_chat_entry->npc == npc) {
        s_rescue_chat_entry = NULL;
        s_rescue_chat_slot = -1;
    }
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e && e->npc == npc) {
            free_town_textures(e);
            free(e->credit_id);
            free(e);
            tefstd_vector_erase(&g_entries, i, NULL);
            break;
        }
    }
}

void npc_extra_init(void) {
    if (g_initialized)
        return;
    g_initialized = true;
    tefstd_vector_init(&g_entries, sizeof(extra_entry_t *));
    tefstd_vector_init(&g_handles, sizeof(patch_handle_t));
    tefstd_vector_init(&g_hooks, sizeof(patch_hook_id_t));
    s_samples_ready = false;

    npc_cls = keep(patchlib_type_get_type("Terraria", "NPC"));
    patch_handle_t main_cls = keep(patchlib_type_get_type("Terraria", "Main"));
    patch_handle_t player_cls = keep(patchlib_type_get_type("Terraria", "Player"));
    patch_handle_t item_cls = keep(patchlib_type_get_type("Terraria", "Item"));

    f_type = field(npc_cls, "type");
    f_active = field(npc_cls, "active");
    f_town = field(npc_cls, "townNPC");
    f_ai_style = field(npc_cls, "aiStyle");
    f_friendly = field(npc_cls, "friendly");
    f_homeless = field(npc_cls, "homeless");
    f_damage = field(npc_cls, "damage");
    f_def_damage = field(npc_cls, "defDamage");
    f_net_update = field(npc_cls, "netUpdate");
    f_catch_item = field(npc_cls, "catchItem");
    f_catch_counter = field(npc_cls, "catchableNPCTempImmunityCounter");
    f_release_owner = field(npc_cls, "releaseOwner");
    f_pos = field(npc_cls, "position");
    f_width = field(npc_cls, "width");
    f_height = field(npc_cls, "height");
    f_who = field(npc_cls, "whoAmI");
    f_life_max = field(npc_cls, "lifeMax");

    f_player_who = field(player_cls, "whoAmI");
    f_player_active = field(player_cls, "active");
    f_player_talk = field(player_cls, "talkNPC");
    f_main_npcs = field(main_cls, "npc");
    f_main_players = field(main_cls, "player");
    f_net_mode = field(main_cls, "netMode");
    f_npc_catchable = field(main_cls, "npcCatchable");
    f_smart_npc = field(main_cls, "SmartInteractNPC");
    f_smart_genuine = field(main_cls, "SmartInteractShowingGenuine");
#ifdef __ANDROID__
    f_hide = field(npc_cls, "hide");
    f_frame = field(npc_cls, "frame");
    f_screen_pos = field(main_cls, "screenPosition");
    f_sprite_batch = field(main_cls, "spriteBatch");
    patch_handle_t sp_prop = patchlib_type_get_property(main_cls, "screenPosition");
    if (patchlib_is_valid(sp_prop)) {
        m_screen_pos_get = keep(patchlib_property_get_get_method(sp_prop));
        patchlib_free(sp_prop);
    }
    m_mouse_world = method(main_cls, "get_MouseWorld", 0);
#endif

    m_can_release = method(npc_cls, "CanReleaseNPCs", 1);
    f_my_player = field(main_cls, "myPlayer");
    m_get_my_player = method(main_cls, "get_myPlayer", 0);
    f_chat_text = field(main_cls, "npcChatText");
    m_set_chat_text = method(main_cls, "set_npcChatText", 1);
    m_get_chat = method(npc_cls, "GetChat", 0);
    m_transform_bound = method(npc_cls, "AI_000_TransformBoundNPC", 2);
    m_captured_item = method(item_cls, "DefaultToCapturedCritter", 1);

    patch_handle_t npc_ids = keep(patchlib_type_get_type("Terraria.ID", "NPCID"));
    patch_handle_t sets = npc_ids ? patchlib_type_get_inner_type(npc_ids, "Sets") : PATCH_NULL;
    if (patchlib_is_valid(sets)) {
        f_shimmer_town = field(sets, "ShimmerTownTransform");
        f_shimmer_npc = field(sets, "ShimmerTransformToNPC");
        f_shimmer_item = field(sets, "ShimmerTransformToItem");
        f_bound_town = field(sets, "BoundTownNPCs");
        patchlib_free(sets);
    }
    f_npc_search = field(npc_ids, "Search");

    patch_handle_t item_ids = keep(patchlib_type_get_type("Terraria.ID", "ItemID"));
    patch_handle_t item_sets = item_ids ? patchlib_type_get_inner_type(item_ids, "Sets") : PATCH_NULL;
    if (patchlib_is_valid(item_sets)) {
        f_kills_to_banner = field(item_sets, "KillsToBanner");
        patchlib_free(item_sets);
    }

    f_bestiary_tracker = field(main_cls, "BestiaryTracker");
    if (patchlib_is_valid(f_bestiary_tracker)) {
        patch_handle_t tracker_type = patchlib_field_get_type_handle(f_bestiary_tracker);
        if (patchlib_is_valid(tracker_type)) {
            f_kills_tracker = field(tracker_type, "Kills");
            if (patchlib_is_valid(f_kills_tracker)) {
                patch_handle_t kills_type = patchlib_field_get_type_handle(f_kills_tracker);
                m_register_kill = method(kills_type, "RegisterKill", 1);
                patchlib_free(kills_type);
            }
        }
        patchlib_free(tracker_type);
    }

#ifdef __ANDROID__
    patch_handle_t tex_assets = keep(patchlib_type_get_type("Terraria.GameContent", "TextureAssets"));
    f_magic_pixel = field(tex_assets, "MagicPixel");
    if (patchlib_is_valid(f_magic_pixel)) {
        patch_handle_t at = patchlib_field_get_type_handle(f_magic_pixel);
        m_asset_value = method(at, "get_Value", 0);
        patchlib_free(at);
    }
    patch_handle_t sb_cls = keep(patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "SpriteBatch"));
    m_sb_draw = method_by_param_type(sb_cls, "Draw", 3, 1, "Rectangle");
#endif

    patch_handle_t pop_cls = keep(patchlib_type_get_type(
            "Terraria.GameContent.Bestiary", "BestiaryDatabaseNPCsPopulator"));
    add_hook(method(pop_cls, "Populate", 1), bestiary_populate_prefix, bestiary_populate_postfix);

    patch_handle_t db_cls = patchlib_type_get_type("Terraria.GameContent.Bestiary", "BestiaryDatabase");
    add_hook(method(db_cls, "Merge", 1), NULL, bestiary_merge_postfix);
    patchlib_free(db_cls);

    add_hook(method(item_cls, "SetDefaults", 2), NULL, item_set_defaults_postfix);
    add_hook(method(npc_cls, "ReleaseNPC", 5), release_npc_prefix, NULL);
#if defined(__ANDROID__)
    add_hook(method(npc_cls, "NPCLoot", 0), NULL, loot_postfix);
#endif

    patch_handle_t bs = patchlib_type_get_type("Terraria.GameContent", "BannerSystem");
    add_hook(method(bs, "NPCtoBanner", 1), npc_to_banner_prefix, NULL);
    add_hook(method(bs, "BannerToItem", 1), banner_to_item_prefix, NULL);
    add_hook(method(bs, "BannerToNPC", 1), banner_to_npc_prefix, NULL);
    patchlib_free(bs);

#if defined(__ANDROID__)
    patch_handle_t prov_cls = patchlib_type_get_type(
            "Terraria.GameContent.ObjectInteractions", "NPCSmartInteractCandidateProvider");
    add_hook(method(prov_cls, "ProvideCandidate", 2), NULL, npc_smart_candidate_postfix);
    patchlib_free(prov_cls);
#else
    f_smart_x = field(main_cls, "SmartInteractX");
    f_smart_projectile = field(main_cls, "SmartInteractProj");
    f_smart_potion = field(main_cls, "SmartInteractPotionOfReturn");
    patch_handle_t smart = keep(patchlib_type_get_type(
            "Terraria.GameContent.ObjectInteractions", "SmartInteractSystem"));
    add_hook(method(smart, "RunQuery", 1), NULL, npc_smart_candidate_postfix);
#endif

    f_variation = field(npc_cls, "townNpcVariationIndex");
    patch_handle_t language = keep(patchlib_type_get_type("Terraria.Localization", "LanguageManager"));
    patch_handle_t culture = keep(patchlib_type_get_type("Terraria.Localization", "GameCulture"));
    f_language_instance = field(language, "Instance");
    m_active_culture = method(language, "get_ActiveCulture", 0);
    f_culture_id = field(culture, "LegacyId");
    f_given_name = field(npc_cls, "_givenName");
    f_unique_info = field(npc_cls, "needsUniqueInfoUpdate");
    f_npc_textures = field(keep(patchlib_type_get_type("Terraria.GameContent", "TextureAssets")), "Npc");
    f_world_random = field(main_cls, "rand");
    m_random_next = method(keep(patchlib_type_get_type("Terraria.Utilities", "UnifiedRandom")), "Next", 1);

    patch_handle_t world_gen = patchlib_type_get_type("Terraria", "WorldGen");
    add_hook(method(world_gen, "clearWorld", 0), NULL, clear_world_postfix);
    patchlib_free(world_gen);

    patch_handle_t world_file = patchlib_type_get_type("Terraria.IO", "WorldFile");
    add_hook(method(world_file, "LoadChests", 1), NULL, load_chests_postfix);
    patchlib_free(world_file);

    TEKLOG_INFO("npc extra: initialized hooks for capture/shimmer/rescue/bestiary/banner/interact");
}

void npc_extra_install_world_hooks(void) {
    if (!g_initialized || s_world_hooks_installed)
        return;
    s_world_hooks_installed = true;

    /* Mono 安装钩子时会编译原方法，可能提前初始化居民外观表。
     * 等 Main.Initialize 完成，确保 LegacyNPCProfile 能使用 Main.Assets。 */
    patch_handle_t main_cls = keep(patchlib_type_get_type("Terraria", "Main"));
    patch_handle_t player_cls = keep(patchlib_type_get_type("Terraria", "Player"));
    add_hook(method(player_cls, "SetTalkNPC", 1), NULL, rescue_talk_postfix);
    add_hook(method(npc_cls, "GiveTownUniqueDataToNPCsThatNeedIt", 2), NULL, town_name_postfix);
    add_hook(method(main_cls, "DrawNPCDirect", 4), town_texture_prefix, town_texture_postfix);
#if defined(__ANDROID__)
    add_hook(method(main_cls, "DrawNPCDirect", 6), town_texture_prefix, town_texture_postfix);
    add_hook(method(main_cls, "DrawNPCs", 1), NULL, draw_npcs_outline_postfix);
#endif
}

void npc_extra_destroy(void) {
    s_rescue_chat_entry = NULL;
    s_rescue_chat_slot = -1;
    if (!g_initialized)
        return;
    for (size_t i = 0; i < tefstd_vector_size(&g_hooks); ++i)
        patchlib_uninstall_hook(*(patch_hook_id_t *)tefstd_vector_at(&g_hooks, i));
    for (size_t i = 0; i < tefstd_vector_size(&g_entries); ++i) {
        extra_entry_t *e = *(extra_entry_t **)tefstd_vector_at(&g_entries, i);
        if (e) {
            free_town_textures(e);
            free(e->credit_id);
            free(e);
        }
    }
    for (size_t i = 0; i < tefstd_vector_size(&g_handles); ++i)
        patchlib_free(*(patch_handle_t *)tefstd_vector_at(&g_handles, i));
    tefstd_vector_destroy(&g_hooks);
    tefstd_vector_destroy(&g_handles);
    tefstd_vector_destroy(&g_entries);
    g_initialized = false;
    s_world_hooks_installed = false;
#ifdef __ANDROID__
    s_has_outline = false;
#endif
    s_has_shimmer_texture = false;
    s_samples_ready = false;
    s_banner_base_ready = false;
#if defined(__ANDROID__)
    g_smart_cand_obj = PATCH_NULL;
#endif
}
