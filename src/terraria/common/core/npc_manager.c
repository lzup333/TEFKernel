/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/npc_manager.h"
#include "internal/terraria/core/npc_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_npc_registry;
bool g_npc_ids_assigned;

bool npc_registry_init(void) {
    g_npc_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_npc_registry, sizeof(terraria_npc_handle_t *));
}

void npc_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_npc_registry);
    g_npc_ids_assigned = false;
}

static int compare_npc(const void *a, const void *b) {
    const terraria_npc_handle_t *pa = *(const terraria_npc_handle_t **) a;
    const terraria_npc_handle_t *pb = *(const terraria_npc_handle_t **) b;

    int cmp = strcmp(pa->parent_modloader_id, pb->parent_modloader_id);
    if (cmp != 0) return cmp;
    cmp = strcmp(pa->parent_id, pb->parent_id);
    if (cmp != 0) return cmp;
    return strcmp(pa->internal_name, pb->internal_name);
}

bool terraria_npc_manager_register_npc(terraria_npc_handle_t *npc_handle) {
    if (!npc_handle || !npc_handle->parent_modloader_id ||
        !npc_handle->parent_id || !npc_handle->internal_name)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **existing =
                tefstd_vector_at(&g_terraria_npc_registry, i);
        if (!existing || !*existing)
            continue;
        if (strcmp((*existing)->parent_modloader_id,
                   npc_handle->parent_modloader_id) == 0 &&
            strcmp((*existing)->parent_id, npc_handle->parent_id) == 0 &&
            strcmp((*existing)->internal_name, npc_handle->internal_name) == 0) {
            TEKLOG_ERROR("duplicate npc registration rejected: %s.%s",
                         npc_handle->parent_id, npc_handle->internal_name);
            return false;
        }
    }

    if (g_npc_ids_assigned)
        TEKLOG_ERROR("npc registered after IDs assigned: %s.%s",
                    npc_handle->parent_id, npc_handle->internal_name);

    return tefstd_vector_push_back(&g_terraria_npc_registry, &npc_handle);
}

bool terraria_npc_manager_unregister_npc_by_id(const int runtime_id) {
    if (runtime_id < 0)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **pp =
                tefstd_vector_at(&g_terraria_npc_registry, i);
        if (!pp || !*pp)
            continue;
        if ((*pp)->runtime_id == runtime_id) {
            npc_manager_forget(*pp);
            const bool removed =
                    tefstd_vector_erase(&g_terraria_npc_registry, i, NULL);
            if (removed)
                terraria_npc_manager_assign_ids(terraria_npc_id_get_count());
            return removed;
        }
    }
    return false;
}

bool terraria_npc_manager_unregister_npc(terraria_npc_handle_t *npc_handle) {
    if (!npc_handle)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **pp =
                tefstd_vector_at(&g_terraria_npc_registry, i);
        if (!pp || *pp != npc_handle)
            continue;
        npc_manager_forget(npc_handle);
        const bool removed =
                tefstd_vector_erase(&g_terraria_npc_registry, i, NULL);
        if (removed && g_npc_ids_assigned)
            terraria_npc_manager_assign_ids(terraria_npc_id_get_count());
        return removed;
    }
    return false;
}

terraria_npc_handle_t *terraria_npc_manager_get_npc(const int runtime_id) {
    const int base = terraria_npc_id_get_count();
    const int nid = runtime_id - base;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (nid < 0 || nid >= (int) count)
        return NULL;
    terraria_npc_handle_t **pp =
            tefstd_vector_at(&g_terraria_npc_registry, (size_t) nid);
    return pp ? *pp : NULL;
}

tefstd_vector_t *terraria_npc_manager_get_npcs(void) {
    return &g_terraria_npc_registry;
}

terraria_npc_handle_t *terraria_npc_manager_find_npc(
        const char *loader, const char *mod, const char *name) {
    if (!loader || !mod || !name)
        return NULL;
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_npc_handle_t **pp =
                tefstd_vector_at(&g_terraria_npc_registry, i);
        if (!pp || !*pp)
            continue;
        if (strcmp((*pp)->parent_modloader_id, loader) == 0 &&
            strcmp((*pp)->parent_id, mod) == 0 &&
            strcmp((*pp)->internal_name, name) == 0)
            return *pp;
    }
    return NULL;
}

bool terraria_npc_manager_assign_ids(const int base_id) {
    const size_t count = tefstd_vector_size(&g_terraria_npc_registry);
    if (count == 0) {
        g_npc_ids_assigned = true;
        return true;
    }
    terraria_npc_handle_t **items = g_terraria_npc_registry.data;
    qsort(items, count, sizeof(terraria_npc_handle_t *), compare_npc);
    for (size_t i = 0; i < count; ++i)
        items[i]->runtime_id = base_id + (int) i;
    g_npc_ids_assigned = true;
    return true;
}
