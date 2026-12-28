/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_TILE_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_TILE_MANAGER_H

#include "terraria/core/tile_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_tile_registry;
extern bool g_tile_ids_assigned;
bool tile_registry_init(void);
void tile_registry_destroy(void);
void terraria_tile_manager_assign_ids(void);
int terraria_tile_id_get_count(void);
void tile_manager_forget(terraria_tile_handle_t *entry);

#ifdef __cplusplus
}
#endif
#endif
