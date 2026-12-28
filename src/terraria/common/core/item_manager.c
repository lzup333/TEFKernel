/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/item_manager.h"
#include "internal/terraria/core/item_manager.h"
#include "internal/terraria/wrapper/item_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_item_registry;
bool g_item_ids_assigned;

bool item_registry_init(void) {
    g_item_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_item_registry, sizeof(terraria_item_handle_t *));
}

void item_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_item_registry);
    g_item_ids_assigned = false;
}

static int compare_item(const void *a, const void *b) {
    const terraria_item_handle_t *item_a = *(const terraria_item_handle_t **) a;
    const terraria_item_handle_t *item_b = *(const terraria_item_handle_t **) b;

    /* 先按 modloader 字典序 */
    int cmp = strcmp(item_a->parent_modloader_id, item_b->parent_modloader_id);
    if (cmp != 0)
        return cmp;

    /* 同一 modloader 内按 mod id 字典序 */
    cmp = strcmp(item_a->parent_id, item_b->parent_id);
    if (cmp != 0)
        return cmp;

    /* 同一 mod 内按 internal_name 字典序 */
    return strcmp(item_a->internal_name, item_b->internal_name);
}

bool terraria_item_manager_register_item(terraria_item_handle_t *item_handle) {
    if (!item_handle || !item_handle->parent_modloader_id ||
        !item_handle->parent_id || !item_handle->internal_name)
        return false;

    /* 检查是否已存在 */
    const size_t count = tefstd_vector_size(&g_terraria_item_registry);
    for (size_t i = 0; i < count; i++) {
        terraria_item_handle_t **existing =
                tefstd_vector_at(&g_terraria_item_registry, i);
        if (!existing || !*existing)
            continue;

        if (strcmp((*existing)->parent_modloader_id,
                   item_handle->parent_modloader_id) == 0 &&
            strcmp((*existing)->parent_id, item_handle->parent_id) == 0 &&
            strcmp((*existing)->internal_name, item_handle->internal_name) == 0) {
            TEKLOG_ERROR("duplicate item registration rejected: %s.%s",
                         item_handle->parent_id ? item_handle->parent_id : "?",
                         item_handle->internal_name ? item_handle->internal_name : "?");
            return false;
        }
    }

    if (g_item_ids_assigned) {
        // ID 已在 Main.Initialize 分配完成。此时新增物品不会获得有效
        // runtime_id，且按 type 索引的静态数组也不会再扩容，直接使用会越界。
        // 这里只告警；Mod 应在游戏初始化前完成注册。
        TEKLOG_ERROR("item registered after IDs assigned: %s.%s.%s "
                    "(runtime_id will stay -1 until re-init)",
                    item_handle->parent_modloader_id ? item_handle->parent_modloader_id : "?",
                    item_handle->parent_id ? item_handle->parent_id : "?",
                    item_handle->internal_name ? item_handle->internal_name : "?");
    }

    /* 加入 registry */
    return tefstd_vector_push_back(&g_terraria_item_registry, &item_handle);
}

bool terraria_item_manager_unregister_item_by_id(const int runtime_id) {
    if (runtime_id < 0)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_item_registry);
    for (size_t i = 0; i < count; i++) {
        terraria_item_handle_t **pp =
                tefstd_vector_at(&g_terraria_item_registry, i);
        if (!pp || !*pp)
            continue;
        if ((*pp)->runtime_id == runtime_id) {
            item_manager_forget(*pp);
            const bool removed =
                    tefstd_vector_erase(&g_terraria_item_registry, i, NULL);
            // registry 按下标紧凑映射 runtime_id，删除后必须重新分配，
            // 否则 get_item / set_defaults_postfix / 存档的索引都会错位。
            if (removed && g_item_ids_assigned)
                terraria_item_manager_assign_ids(terraria_item_id_get_count());
            return removed;
        }
    }
    return false;
}

bool terraria_item_manager_unregister_item(terraria_item_handle_t *item_handle) {
    if (!item_handle)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_item_registry);
    for (size_t i = 0; i < count; i++) {
        terraria_item_handle_t **pp =
                tefstd_vector_at(&g_terraria_item_registry, i);
        if (!pp || *pp != item_handle)
            continue;
        item_manager_forget(item_handle);
        const bool removed =
                tefstd_vector_erase(&g_terraria_item_registry, i, NULL);
        if (removed && g_item_ids_assigned)
            terraria_item_manager_assign_ids(terraria_item_id_get_count());
        return removed;
    }
    return false;
}

terraria_item_handle_t *terraria_item_manager_get_item(int runtime_id) {
    const int index = runtime_id - terraria_item_id_get_count();
    if (index < 0 || (size_t)index >= tefstd_vector_size(&g_terraria_item_registry))
        return NULL;
    terraria_item_handle_t **r = tefstd_vector_at(&g_terraria_item_registry, (size_t)index);
    if (r && *r)
        return *r;

    return NULL;
}

tefstd_vector_t *terraria_item_manager_get_items() {
    return &g_terraria_item_registry;
}

terraria_item_handle_t *terraria_item_manager_find_item(const char *loader,
                                                        const char *mod,
                                                        const char *name) {
    if (!loader || !mod || !name)
        return NULL;
    const size_t count = tefstd_vector_size(&g_terraria_item_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_item_handle_t **pp =
                tefstd_vector_at(&g_terraria_item_registry, i);
        if (!pp || !*pp)
            continue;
        terraria_item_handle_t *h = *pp;
        if (h->parent_modloader_id && h->parent_id && h->internal_name &&
            strcmp(h->parent_modloader_id, loader) == 0 &&
            strcmp(h->parent_id, mod) == 0 &&
            strcmp(h->internal_name, name) == 0)
            return h;
    }
    return NULL;
}

bool terraria_item_manager_assign_ids(const int base_id) {
    const size_t count = tefstd_vector_size(&g_terraria_item_registry);
    if (count == 0)
        return true;

    // 获取底层数组指针进行排序
    terraria_item_handle_t **items = g_terraria_item_registry.data;

    // 排序
    qsort(items, count, sizeof(terraria_item_handle_t *), compare_item);

    // 分配 ID（从 base_id 开始紧凑分配）
    for (size_t i = 0; i < count; i++)
        items[i]->runtime_id = base_id + (int) i;

    g_item_ids_assigned = true;
    return true;
}
