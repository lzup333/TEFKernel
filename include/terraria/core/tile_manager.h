/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_TILE_MANAGER_H
#define TEFKERNEL_CORE_TILE_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_tile_handle_t terraria_tile_handle_t;

DEFINE_FUNCTION(bool, terraria_tile_manager_register_tile,
                terraria_tile_handle_t *tile)

DEFINE_FUNCTION(bool, terraria_tile_manager_unregister_tile,
                terraria_tile_handle_t *tile)

DEFINE_FUNCTION(terraria_tile_handle_t *, terraria_tile_manager_get_tile,
                int runtime_id)

DEFINE_FUNCTION(terraria_tile_handle_t *, terraria_tile_manager_find_tile,
                const char *loader, const char *mod, const char *name)

#ifdef __cplusplus
}
#endif
#endif
