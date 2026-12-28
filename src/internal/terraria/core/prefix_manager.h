/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_PREFIX_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_PREFIX_MANAGER_H

#include "terraria/core/prefix_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_prefix_registry;
extern bool g_prefix_ids_assigned;
bool prefix_registry_init(void);
void prefix_registry_destroy(void);
bool terraria_prefix_manager_assign_ids(int base_id);
int terraria_prefix_id_get_count(void);

#ifdef __cplusplus
}
#endif
#endif
