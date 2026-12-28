/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_PROJECTILE_MANAGER_H
#define TEFKERNEL_CORE_PROJECTILE_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_projectile_handle_t terraria_projectile_handle_t;

DEFINE_FUNCTION(bool, terraria_projectile_manager_register_projectile,
                terraria_projectile_handle_t* projectile_handle)

DEFINE_FUNCTION(bool, terraria_projectile_manager_unregister_projectile_by_id, int runtime_id)

DEFINE_FUNCTION(bool, terraria_projectile_manager_unregister_projectile,
                terraria_projectile_handle_t* projectile_handle)

DEFINE_FUNCTION(terraria_projectile_handle_t*, terraria_projectile_manager_get_projectile, int runtime_id)

DEFINE_FUNCTION(tefstd_vector_t*, terraria_projectile_manager_get_projectiles)

DEFINE_FUNCTION(terraria_projectile_handle_t*, terraria_projectile_manager_find_projectile,
                const char* loader, const char* mod, const char* name)

#ifdef __cplusplus
}
#endif
#endif
