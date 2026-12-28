/* SPDX-License-Identifier: MIT */
#include "terraria/core/content_api.h"
#include "terraria/wrapper/buff_manager.h"
#include "terraria/wrapper/item_manager.h"
#include "terraria/wrapper/npc_manager.h"
#include "terraria/wrapper/prefix_manager.h"
#include "terraria/wrapper/projectile_manager.h"
#include "terraria/wrapper/tile_manager.h"
#include <stdlib.h>
#include <string.h>

#include "internal/terraria/core/buff_manager.h"
#include "internal/terraria/core/item_manager.h"
#include "internal/terraria/core/npc_manager.h"
#include "internal/terraria/core/prefix_manager.h"
#include "internal/terraria/core/projectile_manager.h"
#include "internal/terraria/core/tile_manager.h"

int terraria_content_resolve(terraria_content_kind_t kind, const char *reference) {
    if (!reference)
        return -1;
    const char *first = strchr(reference, ':');
    const char *second = first ? strchr(first + 1, ':') : NULL;
    if (!first || first == reference || !second || second == first + 1 ||
        !second[1] || strchr(second + 1, ':'))
        return -1;
    size_t length = (size_t)(second - reference);
    char *parts = malloc(length + 1);
    if (!parts)
        return -1;
    memcpy(parts, reference, length);
    parts[first - reference] = '\0';
    parts[length] = '\0';
    terraria_content_info_t info;
    bool found = terraria_content_find(kind, parts, parts + (first - reference) + 1,
                                       second + 1, &info);
    free(parts);
    return found ? info.runtime_id : -1;
}

/* 注册表保存不同类型的指针，各结构体的字段偏移并不相同。 */
#define READ_CONTENT(kind, type)                                                  \
    case TERRARIA_CONTENT_##kind: {                                               \
        terraria_##type##_handle_t **slot =                                        \
                tefstd_vector_at(&g_terraria_##type##_registry, index);             \
        if (!slot || !*slot) return false;                                         \
        const terraria_##type##_handle_t *entry = *slot;                            \
        *out = (terraria_content_info_t){                                          \
            entry->parent_modloader_id, entry->parent_id,                          \
            entry->internal_name, entry->runtime_id                                \
        };                                                                        \
        return true;                                                              \
    }

static bool read_content(terraria_content_kind_t kind, size_t index,
                         terraria_content_info_t *out) {
    switch (kind) {
        READ_CONTENT(ITEM, item)
        READ_CONTENT(PROJECTILE, projectile)
        READ_CONTENT(TILE, tile)
        READ_CONTENT(BUFF, buff)
        READ_CONTENT(NPC, npc)
        READ_CONTENT(PREFIX, prefix)
        default: return false;
    }
}
#undef READ_CONTENT

static size_t content_count(terraria_content_kind_t kind) {
    switch (kind) {
        case TERRARIA_CONTENT_ITEM: return tefstd_vector_size(&g_terraria_item_registry);
        case TERRARIA_CONTENT_PROJECTILE: return tefstd_vector_size(&g_terraria_projectile_registry);
        case TERRARIA_CONTENT_TILE: return tefstd_vector_size(&g_terraria_tile_registry);
        case TERRARIA_CONTENT_BUFF: return tefstd_vector_size(&g_terraria_buff_registry);
        case TERRARIA_CONTENT_NPC: return tefstd_vector_size(&g_terraria_npc_registry);
        case TERRARIA_CONTENT_PREFIX: return tefstd_vector_size(&g_terraria_prefix_registry);
        default: return 0;
    }
}

bool terraria_content_find(terraria_content_kind_t kind, const char *loader_id,
                           const char *mod_id, const char *internal_name,
                           terraria_content_info_t *out) {
    if (!mod_id || !internal_name || !out) return false;

    bool found = false;
    terraria_content_info_t match;
    const size_t count = content_count(kind);
    for (size_t index = 0; index < count; ++index) {
        terraria_content_info_t entry;
        if (!read_content(kind, index, &entry) || !entry.mod_id || !entry.internal_name ||
            strcmp(entry.mod_id, mod_id) || strcmp(entry.internal_name, internal_name) ||
            (loader_id && (!entry.loader_id || strcmp(entry.loader_id, loader_id))))
            continue;

        if (found) return false;
        match = entry;
        found = true;
    }
    if (found) *out = match;
    return found;
}

bool terraria_content_get(terraria_content_kind_t kind, int runtime_id,
                          terraria_content_info_t *out) {
    if (runtime_id < 0 || !out) return false;

    const size_t count = content_count(kind);
    for (size_t index = 0; index < count; ++index) {
        terraria_content_info_t entry;
        if (read_content(kind, index, &entry) && entry.runtime_id == runtime_id) {
            *out = entry;
            return true;
        }
    }
    return false;
}
