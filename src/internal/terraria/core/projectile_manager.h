/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_PROJECTILE_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_PROJECTILE_MANAGER_H

#include "terraria/core/projectile_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_projectile_registry;
extern bool g_projectile_ids_assigned;
bool projectile_registry_init(void);
void projectile_registry_destroy(void);
bool terraria_projectile_manager_assign_ids(int base_id);
int terraria_projectile_id_get_count(void);
void projectile_manager_forget(terraria_projectile_handle_t *entry);

#ifdef __cplusplus
}
#endif
#endif
