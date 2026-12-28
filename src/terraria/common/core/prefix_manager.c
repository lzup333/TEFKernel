/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/prefix_manager.h"
#include "internal/terraria/core/prefix_manager.h"
#include "internal/terraria/wrapper/prefix_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_prefix_registry;
bool g_prefix_ids_assigned;

static bool unregister_prefix_at(size_t index);

bool prefix_registry_init(void) {
    g_prefix_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_prefix_registry, sizeof(terraria_prefix_handle_t *));
}

void prefix_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_prefix_registry);
    g_prefix_ids_assigned = false;
}

static int compare_prefix(const void *a, const void *b) {
    const terraria_prefix_handle_t *pa = *(const terraria_prefix_handle_t **) a;
    const terraria_prefix_handle_t *pb = *(const terraria_prefix_handle_t **) b;
    int cmp = strcmp(pa->parent_modloader_id, pb->parent_modloader_id);
    if (cmp != 0) return cmp;
    cmp = strcmp(pa->parent_id, pb->parent_id);
    if (cmp != 0) return cmp;
    return strcmp(pa->internal_name, pb->internal_name);
}



bool terraria_prefix_manager_register_prefix(terraria_prefix_handle_t *prefix_handle) {
    if (!prefix_handle || !prefix_handle->parent_modloader_id || !prefix_handle->parent_id || !prefix_handle->internal_name)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_prefix_handle_t **ex =
            tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (!ex || !*ex) continue;
        if (strcmp((*ex)->parent_modloader_id, prefix_handle->parent_modloader_id) == 0 &&
            strcmp((*ex)->parent_id, prefix_handle->parent_id) == 0 &&
            strcmp((*ex)->internal_name, prefix_handle->internal_name) == 0) {
            TEKLOG_ERROR("duplicate prefix registration rejected: %s.%s",
                         prefix_handle->parent_id, prefix_handle->internal_name);
            return false;
        }
    }

    if (g_prefix_ids_assigned)
        TEKLOG_ERROR("prefix registered after IDs assigned: %s.%s",
                    prefix_handle->parent_id, prefix_handle->internal_name);

    return tefstd_vector_push_back(&g_terraria_prefix_registry, &prefix_handle);
}

bool terraria_prefix_manager_unregister_prefix_by_id(const int runtime_id) {
    if (runtime_id < 0) return false;
    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_prefix_handle_t **pp =
            tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (!pp || !*pp) continue;
        if ((*pp)->runtime_id == runtime_id)
            return unregister_prefix_at(i);
    }
    return false;
}

static bool unregister_prefix_at(size_t index) {
    const bool removed = tefstd_vector_erase(&g_terraria_prefix_registry, index, NULL);
    if (removed && g_prefix_ids_assigned)
        terraria_prefix_manager_assign_ids(terraria_prefix_id_get_count());
    return removed;
}

bool terraria_prefix_manager_unregister_prefix(terraria_prefix_handle_t *prefix_handle) {
    if (!prefix_handle) return false;
    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_prefix_handle_t **pp = tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (pp && *pp == prefix_handle)
            return unregister_prefix_at(i);
    }
    return false;
}

terraria_prefix_handle_t *terraria_prefix_manager_get_prefix(const int runtime_id) {
    const int nid = runtime_id - terraria_prefix_id_get_count();
    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    if (nid < 0 || nid >= (int) count) return NULL;
    terraria_prefix_handle_t **pp =
        tefstd_vector_at(&g_terraria_prefix_registry, (size_t) nid);
    return pp ? *pp : NULL;
}

tefstd_vector_t *terraria_prefix_manager_get_prefixes(void) {
    return &g_terraria_prefix_registry;
}

terraria_prefix_handle_t *terraria_prefix_manager_find_prefix(
        const char *loader, const char *mod, const char *name) {
    if (!loader || !mod || !name) return NULL;
    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_prefix_handle_t **pp =
            tefstd_vector_at(&g_terraria_prefix_registry, i);
        if (!pp || !*pp) continue;
        if (strcmp((*pp)->parent_modloader_id, loader) == 0 &&
            strcmp((*pp)->parent_id, mod) == 0 &&
            strcmp((*pp)->internal_name, name) == 0)
            return *pp;
    }
    return NULL;
}

bool terraria_prefix_manager_assign_ids(const int base_id) {
    const size_t count = tefstd_vector_size(&g_terraria_prefix_registry);
    if (count == 0) { g_prefix_ids_assigned = true; return true; }
    if (base_id + (int) count > 256) {
        TEKLOG_ERROR("prefix: too many prefixes (%d + %zu > 256)",
                     base_id, count);
        return false;
    }
    terraria_prefix_handle_t **items = g_terraria_prefix_registry.data;
    qsort(items, count, sizeof(terraria_prefix_handle_t *), compare_prefix);
    for (size_t i = 0; i < count; ++i)
        items[i]->runtime_id = base_id + (int) i;
    g_prefix_ids_assigned = true;
    TEKLOG_DEBUG("prefix: assigned %zu ids from %d", count, base_id);
    return true;
}
