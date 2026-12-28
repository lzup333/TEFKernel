/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/projectile_manager.h"
#include "internal/terraria/core/projectile_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_projectile_registry;
bool g_projectile_ids_assigned;

bool projectile_registry_init(void) {
    g_projectile_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_projectile_registry, sizeof(terraria_projectile_handle_t *));
}

void projectile_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_projectile_registry);
    g_projectile_ids_assigned = false;
}

static int compare_projectile(const void *a, const void *b) {
    const terraria_projectile_handle_t *pa =
            *(const terraria_projectile_handle_t **) a;
    const terraria_projectile_handle_t *pb =
            *(const terraria_projectile_handle_t **) b;

    int cmp = strcmp(pa->parent_modloader_id, pb->parent_modloader_id);
    if (cmp != 0) return cmp;
    cmp = strcmp(pa->parent_id, pb->parent_id);
    if (cmp != 0) return cmp;
    return strcmp(pa->internal_name, pb->internal_name);
}

bool terraria_projectile_manager_register_projectile(
        terraria_projectile_handle_t *projectile_handle) {
    if (!projectile_handle || !projectile_handle->parent_modloader_id ||
        !projectile_handle->parent_id || !projectile_handle->internal_name)
        return false;

    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_projectile_handle_t **existing =
                tefstd_vector_at(&g_terraria_projectile_registry, i);
        if (!existing || !*existing)
            continue;
        if (strcmp((*existing)->parent_modloader_id,
                   projectile_handle->parent_modloader_id) == 0 &&
            strcmp((*existing)->parent_id, projectile_handle->parent_id) == 0 &&
            strcmp((*existing)->internal_name,
                   projectile_handle->internal_name) == 0) {
            TEKLOG_ERROR("duplicate projectile registration rejected: %s.%s",
                         projectile_handle->parent_id,
                         projectile_handle->internal_name);
            return false;
        }
    }

    if (g_projectile_ids_assigned) {
        TEKLOG_ERROR("projectile registered after IDs assigned: %s.%s "
                    "(runtime_id stays -1 until re-init)",
                    projectile_handle->parent_id,
                    projectile_handle->internal_name);
    }

    return tefstd_vector_push_back(&g_terraria_projectile_registry,
                                   &projectile_handle);
}

bool terraria_projectile_manager_unregister_projectile_by_id(
        const int runtime_id) {
    if (runtime_id < 0)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_projectile_handle_t **pp =
                tefstd_vector_at(&g_terraria_projectile_registry, i);
        if (!pp || !*pp)
            continue;
        if ((*pp)->runtime_id == runtime_id) {
            projectile_manager_forget(*pp);
            const bool removed =
                    tefstd_vector_erase(&g_terraria_projectile_registry, i, NULL);
            if (removed)
                terraria_projectile_manager_assign_ids(
                        terraria_projectile_id_get_count());
            return removed;
        }
    }
    return false;
}

bool terraria_projectile_manager_unregister_projectile(
        terraria_projectile_handle_t *projectile_handle) {
    if (!projectile_handle)
        return false;
    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_projectile_handle_t **pp =
                tefstd_vector_at(&g_terraria_projectile_registry, i);
        if (!pp || *pp != projectile_handle)
            continue;
        projectile_manager_forget(projectile_handle);
        const bool removed =
                tefstd_vector_erase(&g_terraria_projectile_registry, i, NULL);
        if (removed && g_projectile_ids_assigned)
            terraria_projectile_manager_assign_ids(
                    terraria_projectile_id_get_count());
        return removed;
    }
    return false;
}

terraria_projectile_handle_t *terraria_projectile_manager_get_projectile(
        const int runtime_id) {
    const int base = terraria_projectile_id_get_count();
    const int nid = runtime_id - base;
    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    if (nid < 0 || nid >= (int) count)
        return NULL;
    terraria_projectile_handle_t **pp =
            tefstd_vector_at(&g_terraria_projectile_registry, (size_t) nid);
    return pp ? *pp : NULL;
}

tefstd_vector_t *terraria_projectile_manager_get_projectiles() {
    return &g_terraria_projectile_registry;
}

terraria_projectile_handle_t *terraria_projectile_manager_find_projectile(
        const char *loader, const char *mod, const char *name) {
    if (!loader || !mod || !name)
        return NULL;
    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    for (size_t i = 0; i < count; ++i) {
        terraria_projectile_handle_t **pp =
                tefstd_vector_at(&g_terraria_projectile_registry, i);
        if (!pp || !*pp)
            continue;
        if (strcmp((*pp)->parent_modloader_id, loader) == 0 &&
            strcmp((*pp)->parent_id, mod) == 0 &&
            strcmp((*pp)->internal_name, name) == 0)
            return *pp;
    }
    return NULL;
}

bool terraria_projectile_manager_assign_ids(const int base_id) {
    const size_t count = tefstd_vector_size(&g_terraria_projectile_registry);
    if (count == 0) {
        g_projectile_ids_assigned = true;
        return true;
    }
    terraria_projectile_handle_t **items = g_terraria_projectile_registry.data;
    qsort(items, count, sizeof(terraria_projectile_handle_t *),
          compare_projectile);
    for (size_t i = 0; i < count; ++i)
        items[i]->runtime_id = base_id + (int) i;
    g_projectile_ids_assigned = true;
    return true;
}
