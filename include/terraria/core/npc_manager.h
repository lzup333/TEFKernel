/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_NPC_MANAGER_H
#define TEFKERNEL_CORE_NPC_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_npc_handle_t terraria_npc_handle_t;

DEFINE_FUNCTION(bool, terraria_npc_manager_register_npc,
                terraria_npc_handle_t* npc_handle)

DEFINE_FUNCTION(bool, terraria_npc_manager_unregister_npc_by_id, int runtime_id)

DEFINE_FUNCTION(bool, terraria_npc_manager_unregister_npc, terraria_npc_handle_t* npc_handle)

DEFINE_FUNCTION(terraria_npc_handle_t*, terraria_npc_manager_get_npc, int runtime_id)

DEFINE_FUNCTION(tefstd_vector_t*, terraria_npc_manager_get_npcs)

DEFINE_FUNCTION(terraria_npc_handle_t*, terraria_npc_manager_find_npc,
                const char* loader, const char* mod, const char* name)

#ifdef __cplusplus
}
#endif
#endif
