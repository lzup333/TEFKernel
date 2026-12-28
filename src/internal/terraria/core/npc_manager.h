/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_NPC_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_NPC_MANAGER_H

#include "terraria/core/npc_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_npc_registry;
extern bool g_npc_ids_assigned;
bool npc_registry_init(void);
void npc_registry_destroy(void);
bool terraria_npc_manager_assign_ids(int base_id);
int terraria_npc_id_get_count(void);
void npc_manager_forget(terraria_npc_handle_t *entry);

#ifdef __cplusplus
}
#endif
#endif
