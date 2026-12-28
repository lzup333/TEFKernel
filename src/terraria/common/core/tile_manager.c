/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/tile_manager.h"
#include "internal/terraria/core/tile_manager.h"
#include "internal/terraria/wrapper/tile_manager.h"

#include <stdlib.h>
#include <string.h>
#include "internal/log.h"

/* 注册表只保存句柄；玩法数据由对应的 wrapper 管理。 */
tefstd_vector_t g_terraria_tile_registry;
bool g_tile_ids_assigned;

bool tile_registry_init(void) {
    g_tile_ids_assigned = false;
    return tefstd_vector_init(&g_terraria_tile_registry, sizeof(terraria_tile_handle_t *));
}

void tile_registry_destroy(void) {
    tefstd_vector_destroy(&g_terraria_tile_registry);
    g_tile_ids_assigned = false;
}

static bool tiles_match(const terraria_tile_handle_t *left,
                        const terraria_tile_handle_t *right) {
    return strcmp(left->parent_modloader_id, right->parent_modloader_id) == 0 &&
           strcmp(left->parent_id, right->parent_id) == 0 &&
           strcmp(left->internal_name, right->internal_name) == 0;
}

static int compare_tiles(const void *left, const void *right) {
    const terraria_tile_handle_t *a =
            *(terraria_tile_handle_t *const *)left;
    const terraria_tile_handle_t *b =
            *(terraria_tile_handle_t *const *)right;

    int result = strcmp(a->parent_modloader_id, b->parent_modloader_id);
    if (result != 0) {
        return result;
    }

    result = strcmp(a->parent_id, b->parent_id);
    if (result != 0) {
        return result;
    }
    return strcmp(a->internal_name, b->internal_name);
}

bool terraria_tile_manager_register_tile(terraria_tile_handle_t *tile) {
    if (!tile || !tile->parent_modloader_id ||
        !tile->parent_id || !tile->internal_name) {
        return false;
    }

    for (size_t i = 0;
         i < tefstd_vector_size(&g_terraria_tile_registry);
         ++i) {
        terraria_tile_handle_t **existing_ptr =
                tefstd_vector_at(&g_terraria_tile_registry, i);
        if (!existing_ptr || !*existing_ptr) {
            continue;
        }

        if (tiles_match(*existing_ptr, tile)) {
            TEKLOG_ERROR("duplicate tile registration rejected: %s.%s",
                         tile->parent_id, tile->internal_name);
            return false;
        }
    }

    tile->runtime_id = -1;
    return tefstd_vector_push_back(
            &g_terraria_tile_registry, &tile);
}

bool terraria_tile_manager_unregister_tile(terraria_tile_handle_t *tile) {
    if (!tile) {
        return false;
    }

    for (size_t i = 0;
         i < tefstd_vector_size(&g_terraria_tile_registry);
         ++i) {
        terraria_tile_handle_t **current_ptr =
                tefstd_vector_at(&g_terraria_tile_registry, i);
        if (!current_ptr || *current_ptr != tile) {
            continue;
        }

        const bool removed = tefstd_vector_erase(
                &g_terraria_tile_registry, i, PATCH_NULL);
        if (removed) {
            tile_manager_forget(tile);
        }
        if (removed && g_tile_ids_assigned) {
            terraria_tile_manager_assign_ids();
            terraria_tile_manager_resize();
        }
        return removed;
    }
    return false;
}

terraria_tile_handle_t *terraria_tile_manager_get_tile(int runtime_id) {
    const int index = runtime_id - terraria_tile_id_get_count();
    if (index < 0 ||
        (size_t)index >=
                tefstd_vector_size(&g_terraria_tile_registry)) {
        return NULL;
    }

    terraria_tile_handle_t **tile_ptr =
            tefstd_vector_at(
                    &g_terraria_tile_registry, (size_t)index);
    return tile_ptr ? *tile_ptr : NULL;
}

terraria_tile_handle_t *terraria_tile_manager_find_tile(const char *loader,
                                                        const char *mod,
                                                        const char *name) {
    if (!loader || !mod || !name) {
        return NULL;
    }

    for (size_t i = 0;
         i < tefstd_vector_size(&g_terraria_tile_registry);
         ++i) {
        terraria_tile_handle_t **tile_ptr =
                tefstd_vector_at(&g_terraria_tile_registry, i);
        if (!tile_ptr || !*tile_ptr) {
            continue;
        }

        terraria_tile_handle_t *tile = *tile_ptr;
        if (tile->parent_modloader_id && tile->parent_id &&
            tile->internal_name &&
            strcmp(tile->parent_modloader_id, loader) == 0 &&
            strcmp(tile->parent_id, mod) == 0 &&
            strcmp(tile->internal_name, name) == 0) {
            return tile;
        }
    }
    return NULL;
}

void terraria_tile_manager_assign_ids(void) {
    const size_t count =
            tefstd_vector_size(&g_terraria_tile_registry);
    qsort(g_terraria_tile_registry.data, count,
          sizeof(terraria_tile_handle_t *), compare_tiles);

    for (size_t i = 0; i < count; ++i) {
        terraria_tile_handle_t **tile_ptr =
                tefstd_vector_at(&g_terraria_tile_registry, i);
        if (tile_ptr && *tile_ptr) {
            (*tile_ptr)->runtime_id =
                    terraria_tile_id_get_count() + (int)i;
        }
    }
    g_tile_ids_assigned = true;
}
