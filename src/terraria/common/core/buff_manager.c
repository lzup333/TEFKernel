/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/buff_manager.h"
#include "internal/terraria/core/buff_manager.h"
#include "internal/terraria/wrapper/buff_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_buff_registry;
bool g_buff_ids_assigned;

bool buff_registry_init(void) {
    g_buff_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_buff_registry, sizeof(terraria_buff_handle_t *));
}

void buff_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_buff_registry);
    g_buff_ids_assigned = false;
}

static int compare_buff(const void *a, const void *b) {
    const terraria_buff_handle_t *pa = *(const terraria_buff_handle_t **) a;
    const terraria_buff_handle_t *pb = *(const terraria_buff_handle_t **) b;

    int cmp = strcmp(pa->parent_modloader_id, pb->parent_modloader_id);
    if (cmp != 0) return cmp;
    cmp = strcmp(pa->parent_id, pb->parent_id);
    if (cmp != 0) return cmp;
    return strcmp(pa->internal_name, pb->internal_name);
}

bool terraria_buff_manager_register_buff(terraria_buff_handle_t *buff_handle) {
    if (!buff_handle || !buff_handle->parent_modloader_id ||
        !buff_handle->parent_id || !buff_handle->internal_name)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_buff_handle_t **existing =
                tefstd_vector_at(&g_terraria_buff_registry, i);
        if (!existing || !*existing)
            continue;
        if (strcmp((*existing)->parent_modloader_id,
                   buff_handle->parent_modloader_id) == 0 &&
            strcmp((*existing)->parent_id, buff_handle->parent_id) == 0 &&
            strcmp((*existing)->internal_name,
                   buff_handle->internal_name) == 0) {
            TEKLOG_ERROR("duplicate buff registration rejected: %s.%s",
                         buff_handle->parent_id, buff_handle->internal_name);
            return false;
        }
    }

    if (g_buff_ids_assigned)
        TEKLOG_ERROR("buff registered after IDs assigned: %s.%s", buff_handle->parent_id,
                    buff_handle->internal_name);

    return tefstd_vector_push_back(&g_terraria_buff_registry, &buff_handle);
}

bool terraria_buff_manager_unregister_buff_by_id(const int runtime_id) {
    if (runtime_id < 0)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_buff_handle_t **pp =
                tefstd_vector_at(&g_terraria_buff_registry, i);
        if (!pp || !*pp)
            continue;
        if ((*pp)->runtime_id == runtime_id) {
            buff_manager_forget(*pp);
            const bool removed =
                    tefstd_vector_erase(&g_terraria_buff_registry, i, NULL);
            if (removed)
                terraria_buff_manager_assign_ids(terraria_buff_id_get_count());
            return removed;
        }
    }
    return false;
}

bool terraria_buff_manager_unregister_buff(terraria_buff_handle_t *buff_handle) {
    if (!buff_handle)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_buff_handle_t **pp =
                tefstd_vector_at(&g_terraria_buff_registry, i);
        if (!pp || *pp != buff_handle)
            continue;
        buff_manager_forget(buff_handle);
        const bool removed =
                tefstd_vector_erase(&g_terraria_buff_registry, i, NULL);
        if (removed && g_buff_ids_assigned)
            terraria_buff_manager_assign_ids(terraria_buff_id_get_count());
        return removed;
    }
    return false;
}

terraria_buff_handle_t *terraria_buff_manager_get_buff(const int runtime_id) {
    const int base = terraria_buff_id_get_count();
    const int nid = runtime_id - base;
    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    if (nid < 0 || nid >= (int) count)
        return NULL;
    terraria_buff_handle_t **pp =
            tefstd_vector_at(&g_terraria_buff_registry, (size_t) nid);
    return pp ? *pp : NULL;
}

tefstd_vector_t *terraria_buff_manager_get_buffs(void) {
    return &g_terraria_buff_registry;
}

terraria_buff_handle_t *terraria_buff_manager_find_buff(const char *loader, const char *mod,
                                                        const char *name) {
    if (!loader || !mod || !name)
        return NULL;
    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_buff_handle_t **pp = tefstd_vector_at(&g_terraria_buff_registry, i);
        if (!pp || !*pp)
            continue;
        if (strcmp((*pp)->parent_modloader_id, loader) == 0 &&
            strcmp((*pp)->parent_id, mod) == 0 &&
            strcmp((*pp)->internal_name, name) == 0)
            return *pp;
    }
    return NULL;
}

bool terraria_buff_manager_assign_ids(const int base_id) {
    const size_t count = tefstd_vector_size(&g_terraria_buff_registry);
    if (count == 0) {
        g_buff_ids_assigned = true;
        return true;
    }
    terraria_buff_handle_t **items = g_terraria_buff_registry.data;
    qsort(items, count, sizeof(terraria_buff_handle_t *), compare_buff);
    for (size_t i = 0; i < count; ++i)
        items[i]->runtime_id = base_id + (int) i;
    g_buff_ids_assigned = true;
    return true;
}
