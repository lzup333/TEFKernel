/*******************************************************************************
 * tefkernel - prefix_manager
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
 * Created: 2026/10/30
 *******************************************************************************/

#include "internal/terraria/wrapper/prefix_manager.h"

#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal/log.h"
#include "internal/terraria/wrapper/item_manager.h"
#include "patchlib/field.h"
#if __ANDROID__
#include "patchlib/il2cpp_api.h"
#endif
#include "patchlib/method.h"
#include "patchlib/struct/array.h"
#include "patchlib/type.h"
#include "terraria/wrapper/language_manager.h"


/* ==================== 引擎句柄 ==================== */
static patch_handle_t prefix_id_count = PATCH_NULL;   /* PrefixID.Count */
static int g_prefix_base = 98;

static patch_handle_t f_lang_prefix = PATCH_NULL;     /* Lang.prefix (LocalizedText[]) */

static patch_handle_t f_item_prefix  = PATCH_NULL;    /* Item.prefix (byte) */
static patch_handle_t f_item_type    = PATCH_NULL;    /* Item.type (int) */

static patch_handle_t m_item_prefix  = PATCH_NULL;    /* Item.Prefix(int) */
static patch_handle_t m_item_reset   = PATCH_NULL;    /* Item.ResetStats(int) */
static patch_handle_t m_item_roll    = PATCH_NULL;    /* Item.GetRollablePrefixes() */
static patch_handle_t m_item_try_stats = PATCH_NULL;  /* Item.TryGetPrefixStatMultipliersForItem(...) */

static patch_hook_id_t h_prefix     = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_rollable   = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_try_stats  = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t h_weighted_roll = PATCH_HOOK_INVALID_ID;

/* 原版等概率选择数组元素；自定义词缀使用回调权重。 */
static bool weighted_roll_prefix(patch_handle_t item, void **args,
                                 const patch_method_signature_t *sig, void *result) {
    (void)sig;
    if (!tefstd_vector_size(&g_terraria_prefix_registry)) return false;
    if (!args || !args[0] || !args[1] || !result) return false;
    int *rolled_prefix = *(int **)args[1];
    if (!rolled_prefix) return false;
    patch_handle_t random = *(patch_handle_t *)args[0];
    patch_handle_t candidates = PATCH_NULL;
    if (!patchlib_method_invoke_args(m_item_roll, item, &candidates, NULL) || !candidates)
        return false;
    const size_t count = patchlib_array_length(candidates);
    if (!count) { patchlib_free(candidates); return false; }
    double *weights = calloc(count, sizeof(*weights));
    if (!weights) { patchlib_free(candidates); return false; }
    double total = 0;
    bool has_custom = false;
    for (size_t i = 0; i < count; ++i) {
        int id = 0;
        patchlib_array_at(candidates, i, &id);
        terraria_prefix_handle_t *prefix = NULL;
        for (size_t j = 0; j < tefstd_vector_size(&g_terraria_prefix_registry); ++j) {
            terraria_prefix_handle_t **entry = tefstd_vector_at(&g_terraria_prefix_registry, j);
            if (entry && *entry && (*entry)->runtime_id == id) { prefix = *entry; break; }
        }
        has_custom |= prefix != NULL;
        double weight = prefix && prefix->prefix_ops.roll_chance ? prefix->prefix_ops.roll_chance(prefix, item) : 1;
        if (isfinite(weight) && weight > 0) weights[i] = weight;
        total += weights[i];
    }
    if (!has_custom) {
        free(weights);
        patchlib_free(candidates);
        return false;
    }
    if (total <= 0 || !isfinite(total)) {
        free(weights);
        patchlib_free(candidates);
        *rolled_prefix = 0;
        *(bool *)result = false;
        return true;
    }
    patch_handle_t cls = patchlib_type_get_type("Terraria.Utilities", "UnifiedRandom");
    patch_handle_t next = cls ? patchlib_type_get_method_by_param_count(cls, "NextDouble", 0) : PATCH_NULL;
    double roll = 0;
    bool ok = next && patchlib_method_invoke_args(next, random, &roll, NULL);
    patchlib_free(next);
    patchlib_free(cls);
    if (!ok || !isfinite(total) || total <= 0) {
        free(weights);
        patchlib_free(candidates);
        return false;
    }
    roll *= total;
    int selected = 0;
    for (size_t i = 0; i < count; ++i) {
        int id = 0;
        patchlib_array_at(candidates, i, &id);
        double weight = weights[i];
        if (weight <= 0) continue;
        selected = id;
        roll -= weight;
        if (roll < 0) break;
    }
    free(weights);
    patchlib_free(candidates);
    *rolled_prefix = selected;
    *(bool *)result = selected != 0;
    return true;
}


/* 每个自定义 id 对应的 LocalizedText 句柄（Android 需 gchandle 钉住）。 */
static patch_handle_t g_prefix_text[256];
#if defined(__ANDROID__)
static void *g_prefix_text_pin[256];
#endif

/* ==================== 注册表 ==================== */



/* 与 item 同构：item_name_<loader>_<mod>.<name>
 * 前缀用 prefix_name_<loader>_<mod>.<name> */
static bool build_prefix_name_key(const terraria_prefix_handle_t *h,
                                  char *buf, const size_t cap) {
    if (!h || !buf || cap == 0) return false;
    const char *loader = h->parent_modloader_id ? h->parent_modloader_id : "?";
    const char *mod    = h->parent_id           ? h->parent_id           : "?";
    const char *name   = h->internal_name       ? h->internal_name       : "?";
    const int n = snprintf(buf, cap, "prefix_name_%s_%s.%s", loader, mod, name);
    return n > 0 && (size_t) n < cap;
}

int terraria_prefix_id_get_count(void) {
    int c = 0;
    if (patchlib_is_valid(prefix_id_count))
        patchlib_field_get_value(prefix_id_count, NULL, &c);
    return c > 0 ? c : g_prefix_base;
}

int terraria_prefix_manager_remaining_slots(void) {
    if (g_terraria_prefix_registry.data == NULL)
        return 0;
    const int base = terraria_prefix_id_get_count();
    const int used = (int) tefstd_vector_size(&g_terraria_prefix_registry);
    return (256 - base) - used;
}

















/* ==================== Lang.prefix 扩容 ==================== */

/* PrefixID.Sets.* 按 PrefixID.Count 定长的静态 bool[]。
 * 原版自然掷前缀路径会用 prefix 直接索引，自定义 id 必须扩容。
 * 与 item_manager 的 resize_all_class_sets 同构：
 *   - 只处理静态、非 const、数组类型字段；
 *   - 长度 near base 且 < 256 才扩；
 *   - 新槽用原数组众数填充（ReducedNaturalChance 默认 false，众数即 false）。 */
static void resize_prefix_id_sets(void) {
    patch_handle_t id_cls = patchlib_type_get_type("Terraria.ID", "PrefixID");
    if (!patchlib_is_valid(id_cls)) {
        TEKLOG_DEBUG("prefix: PrefixID not found");
        return;
    }
    patch_handle_t sets = patchlib_type_get_inner_type(id_cls, "Sets");
    patchlib_free(id_cls);
    if (!patchlib_is_valid(sets)) {
        TEKLOG_DEBUG("prefix: PrefixID+Sets not found");
        return;
    }

    tefstd_vector_t fields;
    tefstd_vector_init(&fields, sizeof(patch_handle_t));
    patchlib_type_get_fields(sets, false, &fields);
    if (!fields.data || fields.size <= 0) {
        TEKLOG_DEBUG("prefix: PrefixID.Sets has no fields");
        patchlib_free(sets);
        tefstd_vector_destroy(&fields);
        return;
    }

    const int base = terraria_prefix_id_get_count();
    int resized = 0, skipped = 0, error = 0;

    for (size_t i = 0; i < fields.size; ++i) {
        const int new_size = 256;
        patch_handle_t field = *(patch_handle_t *) tefstd_vector_at(&fields, i);
        if (!patchlib_is_valid(field)) {
            error++;
            continue;
        }

        const char *name = patchlib_field_get_name(field);
        /* 跳过非静态、const、非数组（Factory 不是数组；Count 是 const） */
        if (!patchlib_field_is_static(field) ||
            patchlib_field_is_const(field) ||
            !name || strcmp(name, "Factory") == 0 || strcmp(name, "Count") == 0) {
            patchlib_free(field);
            skipped++;
            continue;
        }

        patch_handle_t array = PATCH_NULL;
        patchlib_field_get_value(field, NULL, &array);
        if (!patchlib_is_valid(array)) {
            patchlib_free(field);
            skipped++;
            continue;
        }

        const size_t len = patchlib_array_length(array);
        /* 只扩“长度接近 base 且 < 256”的数组；其它长度（非按 prefix 索引）跳过 */
        const bool near_base =
                len + 8 >= (size_t) base && len < (size_t) new_size;
        if (!near_base) {
            TEKLOG_DEBUG("prefix: PrefixID.Sets.%s len=%zu, skip",
                         name ? name : "?", len);
            patchlib_free(array);
            patchlib_free(field);
            skipped++;
            continue;
        }

        patch_handle_t bigger = patchlib_array_resize(array, (size_t) new_size, NULL);
        if (patchlib_is_valid(bigger)) {
            /* 新槽用原数组众数填充（ReducedNaturalChance 众数是 false） */
            patchlib_field_set_value(field, NULL, &bigger);
            patchlib_free(bigger);
            TEKLOG_DEBUG("prefix: PrefixID.Sets.%s %zu -> %d",
                        name ? name : "?", len, new_size);
            resized++;
        } else {
            TEKLOG_ERROR("prefix: PrefixID.Sets.%s resize failed", name ? name : "?");
            error++;
        }
        patchlib_free(array);
        patchlib_free(field);
    }

    tefstd_vector_destroy(&fields);
    patchlib_free(sets);
    TEKLOG_DEBUG("prefix: PrefixID.Sets resized=%d skipped=%d errors=%d",
                resized, skipped, error);
}

/* 与 item_manager 的 resize_array 同构：
 *  - arr 为 null：allow_create 时新建 256 长（LocalizedText[] 引用数组）；
 *  - arr 长度不足：resize 到 256。
 * 引用数组不能用 dvalue（桌面端会崩），新槽留 null，由 init_localized_text 写入。 */
void terraria_prefix_manager_resize() {
    resize_prefix_id_sets();

    if (!patchlib_is_valid(f_lang_prefix)) {
        TEKLOG_DEBUG("prefix: Lang.prefix field not resolved");
        return;
    }

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(f_lang_prefix, NULL, &arr);

    if (!patchlib_is_valid(arr)) {
        /* 与 item 的 resize_array 同构：用 LocalizedText 类型新建数组 */
        patch_handle_t text_cls = patchlib_type_get_type(
                "Terraria.Localization", "LocalizedText");
        if (!patchlib_is_valid(text_cls)) {
            TEKLOG_ERROR("prefix: LocalizedText type not found");
            return;
        }
        patch_handle_t narray = patchlib_array_create(256, text_cls);
        patchlib_free(text_cls);
        if (!patchlib_is_valid(narray)) {
            TEKLOG_ERROR("prefix: create Lang.prefix (256) failed");
            return;
        }
        patchlib_field_set_value(f_lang_prefix, NULL, &narray);
        patchlib_free(narray);
        TEKLOG_DEBUG("prefix: Lang.prefix created (256)");
        return;
    }

    const size_t len = patchlib_array_length(arr);
    if (len >= 256) {
        patchlib_free(arr);
        return;
    }

    patch_handle_t bigger = patchlib_array_resize(arr, 256, NULL);
    if (patchlib_is_valid(bigger)) {
        patchlib_field_set_value(f_lang_prefix, NULL, &bigger);
        patchlib_free(bigger);
        TEKLOG_DEBUG("prefix: Lang.prefix %zu -> 256", len);
    } else {
        TEKLOG_ERROR("prefix: Lang.prefix resize failed (len=%zu)", len);
    }
    patchlib_free(arr);
}

/* ==================== Lang.prefix 填充 ==================== */

/* 参照 item_manager 的 init_localized_text：
 * 先 resize，再用 key "prefix_name_<loader>_<mod>.<name>" 查文本写入。 */
void terraria_prefix_manager_init_localized_text(void) {
    terraria_prefix_manager_resize();
    if (!patchlib_is_valid(f_lang_prefix)) return;

    patch_handle_t arr = PATCH_NULL;
    patchlib_field_get_value(f_lang_prefix, NULL, &arr);
    if (!patchlib_is_valid(arr)) return;

    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_prefix_handle_t **pp =
            tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (!pp || !*pp) continue;
        terraria_prefix_handle_t *h = *pp;
        if (h->runtime_id < 0 || h->runtime_id > 255) continue;

        char key[256];
        if (!build_prefix_name_key(h, key, sizeof(key))) {
            TEKLOG_DEBUG("prefix: key too long for %s", h->internal_name);
            continue;
        }

        patch_handle_t text =
                terraria_language_manager_get_localized_text(key);
        if (!patchlib_is_valid(text)) {
            TEKLOG_DEBUG("prefix: get_localized_text('%s') failed", key);
            continue;
        }

        if (!patchlib_array_set(arr, (size_t) h->runtime_id, &text))
            TEKLOG_DEBUG("prefix: set Lang.prefix[%d] failed", h->runtime_id);

#if defined(__ANDROID__)
        if (g_prefix_text_pin[h->runtime_id] && il2cpp_gchandle_free) {
            il2cpp_gchandle_free(g_prefix_text_pin[h->runtime_id]);
            g_prefix_text_pin[h->runtime_id] = NULL;
        }
        if (il2cpp_gchandle_new)
            g_prefix_text_pin[h->runtime_id] =
                    il2cpp_gchandle_new(text, false);
#endif
        g_prefix_text[h->runtime_id] = text;
    }

    patchlib_free(arr);
    TEKLOG_DEBUG("prefix: Lang.prefix filled (%zu custom)", count);
}

/* ==================== 字段读写辅助 ==================== */

static void set_item_prefix_value(patch_handle_t inst, int v) {
    if (!patchlib_is_valid(f_item_prefix) || !patchlib_is_valid(inst)) return;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    unsigned char b = (unsigned char) v;
    patchlib_field_set_value(f_item_prefix, inst, &b);
}

/* ==================== 钩子：TryGetPrefixStatMultipliersForItem ==================== */

/* 参数顺序（共 11 参）：
 *   [0] int   rolledPrefix
 *   [1..10] out（args[i] 是 T**） */
static bool item_try_get_stats_prefix(patch_handle_t this, void **args,
                                      const patch_method_signature_t *sig,
                                      void *result) {
    (void) sig;
    if (!args || !args[0] || !args[1] || !args[2] || !args[3] || !args[4] ||
        !args[5] || !args[6] || !args[7] || !args[8] || !args[9] || !args[10] ||
        !result)
        return false;

    const int pre = *(int *) args[0];
    const int base = terraria_prefix_id_get_count();
    if (pre < base) return false;   /* 原版前缀：走原方法 */

    terraria_prefix_handle_t *h = terraria_prefix_manager_get_prefix(pre);
    if (!h) return false;

    /* 自定义前缀：跳过原方法，自己写 out + __result。
     * 原方法对 pre >= 98 走 default，out 基线 1/0；我们在此基础上叠加。 */
    float dmg = 1.0f, kb = 1.0f, spd = 1.0f, size = 1.0f,
          shtspd = 1.0f, mcst = 1.0f;
    int crt = 0, tagdmg = 0, arpen = 0;

    float d_dmg = 1.0f, d_kb = 1.0f, d_spd = 1.0f, d_size = 1.0f,
          d_shtspd = 1.0f, d_mcst = 1.0f;
    int d_crt = 0, d_tagdmg = 0, d_arpen = 0;
    if (h->prefix_ops.apply_stats)
         *(bool *) result = h->prefix_ops.apply_stats(h, this, &d_dmg, &d_kb, &d_spd, &d_size,
                                  &d_shtspd, &d_mcst, &d_crt,
                                  &d_tagdmg, &d_arpen);

    dmg    *= d_dmg;
    kb     *= d_kb;
    spd    *= d_spd;
    size   *= d_size;
    shtspd *= d_shtspd;
    mcst   *= d_mcst;
    crt    += d_crt;
    tagdmg += d_tagdmg;
    arpen  += d_arpen;

    float value = 1.0f * dmg * (2.0f - spd) * (2.0f - mcst) * size * kb * shtspd
                  * (1.0f + (float) crt * 0.02f)
                  * (1.0f + (float) arpen * 0.015f)
                  * (1.0f + (float) tagdmg * 0.03f);
    if (h->prefix_ops.modify_value) {
        float vm = 1.0f;
        h->prefix_ops.modify_value(h, this, &vm);
        value *= vm;
    }

    **(float **) args[1]  = dmg;
    **(float **) args[2]  = kb;
    **(float **) args[3]  = spd;
    **(float **) args[4]  = size;
    **(float **) args[5]  = shtspd;
    **(float **) args[6]  = mcst;
    **(int   **) args[7]  = crt;
    **(int   **) args[8]  = tagdmg;
    **(int   **) args[9]  = arpen;
    **(float **) args[10] = value;

    /* 原方法返回 bool（前缀是否可用）。跳过原方法时必须显式写 true，
     * 否则 Harmony 用默认 false，Item.Prefix 不生效。 */
    return true;   /* 跳过原方法 */
}

/* ==================== 钩子：Item.Prefix(int) ==================== */

static void item_prefix_postfix(patch_handle_t this, void **args, void *result,
                                const patch_method_signature_t *sig) {
    (void) sig;
    if (!this || !args || !args[0] || !result || !*(bool *)result) return;

    const int pre = *(int *) args[0];
    const int base = terraria_prefix_id_get_count();
    if (pre < base) return;

    terraria_prefix_handle_t *h = terraria_prefix_manager_get_prefix(pre);
    if (!h) {
        set_item_prefix_value(this, 0);
        return;
    }

    set_item_prefix_value(this, pre);

    TEKLOG_DEBUG("prefix: applied %s (id=%d)", h->internal_name, pre);
}

/* ==================== 钩子：GetRollablePrefixes ==================== */

/* 原版返回 int[]（静态共享数组，可能为 null）。
 * 复制成新数组并追加匹配的自定义 id，避免污染原版静态数组。
 *
 * 防御：result 可能为 0（方法返回 null）或非法（跨域/已释放），
 * 必须先判 PATCH_NULL 再 patchlib_is_valid，避免 GCHandle.FromIntPtr(垃圾)。 */
static void item_rollable_postfix(patch_handle_t this, void **args, void *result,
                                  const patch_method_signature_t *sig) {
    (void) args; (void) sig;
    if (!this || !result) return;

    const size_t custom = tefstd_vector_size(&g_terraria_prefix_registry);
    if (custom == 0) return;

    patch_handle_t orig = *(patch_handle_t *)result;
    if (!orig || !patchlib_is_valid(orig))
        return;
    const size_t orig_len = patchlib_array_length(orig);
    if (patchlib_array_element_size(orig) != sizeof(int))
        return;

    const terraria_prefix_category_t category = terraria_item_manager_get_prefix_category(this);
    const int base = terraria_prefix_id_get_count();
    const int max_extra = 256 - base;
    int extra[256];
    int extra_n = 0;

    for (size_t i = 0; i < custom && extra_n < max_extra; ++i) {
        terraria_prefix_handle_t **pp =
            tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (!pp || !*pp) continue;
        terraria_prefix_handle_t *h = *pp;
        if (h->runtime_id < base || h->runtime_id > 255) continue;
        if (h->category == TERRARIA_PREFIX_CAT_NONE ||
            (h->category != TERRARIA_PREFIX_CAT_ANY && h->category != category))
            continue;
        if (h->prefix_ops.can_roll && !h->prefix_ops.can_roll(h, this))
            continue;
        extra[extra_n++] = h->runtime_id;
    }
    if (extra_n == 0) return;

    const size_t new_len = orig_len + (size_t) extra_n;
    patch_handle_t int_type = patchlib_get_basic_type(PATCH_INT32);
    if (!patchlib_is_valid(int_type)) return;

    patch_handle_t merged = patchlib_array_create(new_len, int_type);
    patchlib_free(int_type);
    if (!patchlib_is_valid(merged)) {
        TEKLOG_DEBUG("prefix: create rollable array failed (len=%zu)", new_len);
        return;
    }

    if (orig_len > 0 && !patchlib_array_copy(merged, orig, orig_len)) {
        TEKLOG_DEBUG("prefix: copy %zu rollable prefixes failed", orig_len);
        patchlib_free(merged);
        return;
    }

    for (int i = 0; i < extra_n; ++i) {
        int v = extra[i];
        if (!patchlib_array_set(merged, orig_len + (size_t) i, &v))
            TEKLOG_DEBUG("prefix: set extra[%d] failed", i);
    }

    *(patch_handle_t *) result = merged;
}

/* ==================== 生命周期 ==================== */

void terraria_prefix_manager_init(void) {
    if (!prefix_registry_init()) {
        TEKLOG_ERROR("prefix: vector init failed");
        return;
    }

    patch_handle_t id_cls = patchlib_type_get_type("Terraria.ID", "PrefixID");
    if (patchlib_is_valid(id_cls)) {
        prefix_id_count = patchlib_type_get_field(id_cls, "Count");
        patchlib_free(id_cls);
    }

    patch_handle_t lang_cls = patchlib_type_get_type("Terraria", "Lang");
    if (patchlib_is_valid(lang_cls)) {
        f_lang_prefix = patchlib_type_get_field(lang_cls, "prefix");
        patchlib_free(lang_cls);
    }

    patch_handle_t item_cls = patchlib_type_get_type("Terraria", "Item");
    if (!patchlib_is_valid(item_cls)) {
        TEKLOG_ERROR("prefix: Terraria.Item not found");
        return;
    }

    f_item_prefix = patchlib_type_get_field(item_cls, "prefix");
    f_item_type   = patchlib_type_get_field(item_cls, "type");

    /* 两参数版本也由重铸界面直接调用。 */
    m_item_prefix = patchlib_type_get_method_by_param_count(item_cls, "Prefix", 2);
    m_item_reset  = patchlib_type_get_method_by_param_count(item_cls, "ResetStats", 1);
    m_item_roll   = patchlib_type_get_method_by_param_count(item_cls, "GetRollablePrefixes", 0);
    m_item_try_stats = patchlib_type_get_method_by_param_count(
            item_cls, "TryGetPrefixStatMultipliersForItem", 11);

    if (patchlib_is_valid(m_item_prefix))
        h_prefix = patchlib_install_prepost_hook(m_item_prefix, NULL,
                                                 item_prefix_postfix);
    if (patchlib_is_valid(m_item_roll))
        h_rollable = patchlib_install_prepost_hook(m_item_roll, NULL,
                                                   item_rollable_postfix);
    patch_handle_t roll = patchlib_type_get_method_by_param_count(item_cls, "RollAPrefix", 2);
    if (patchlib_is_valid(roll))
        h_weighted_roll = patchlib_install_prepost_hook(roll, weighted_roll_prefix, NULL);
    patchlib_free(roll);
    if (patchlib_is_valid(m_item_try_stats)) {
        h_try_stats = patchlib_install_prepost_hook(m_item_try_stats, item_try_get_stats_prefix,
                                                    NULL);
        TEKLOG_DEBUG("prefix: hooked TryGetPrefixStatMultipliersForItem (%d)",
                    (int) h_try_stats);
    } else {
        TEKLOG_DEBUG("prefix: TryGetPrefixStatMultipliersForItem not found "
                    "(custom stats will NOT apply)");
    }
}

void terraria_prefix_manager_destroy(void) {
    if (h_weighted_roll != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_weighted_roll);
        h_weighted_roll = PATCH_HOOK_INVALID_ID;
    }
    if (h_prefix != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_prefix);
        h_prefix = PATCH_HOOK_INVALID_ID;
    }
    if (h_rollable != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_rollable);
        h_rollable = PATCH_HOOK_INVALID_ID;
    }
    if (h_try_stats != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(h_try_stats);
        h_try_stats = PATCH_HOOK_INVALID_ID;
    }

#if defined(__ANDROID__)
    for (int i = 0; i < 256; ++i) {
        if (g_prefix_text_pin[i] && il2cpp_gchandle_free) {
            il2cpp_gchandle_free(g_prefix_text_pin[i]);
            g_prefix_text_pin[i] = NULL;
        }
    }
#endif
    memset(g_prefix_text, 0, sizeof(g_prefix_text));
    prefix_registry_destroy();
}
