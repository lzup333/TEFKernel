/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_BUFF_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_BUFF_MANAGER_H

#include "terraria/core/buff_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_buff_registry;
extern bool g_buff_ids_assigned;
bool buff_registry_init(void);
void buff_registry_destroy(void);
bool terraria_buff_manager_assign_ids(int base_id);
int terraria_buff_id_get_count(void);
void buff_manager_forget(terraria_buff_handle_t *entry);

#ifdef __cplusplus
}
#endif
#endif
