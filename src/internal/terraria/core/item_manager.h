/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_ITEM_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_ITEM_MANAGER_H

#include "terraria/core/item_manager.h"
#include "tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

extern tefstd_vector_t g_terraria_item_registry;
extern bool g_item_ids_assigned;
bool item_registry_init(void);
void item_registry_destroy(void);
bool terraria_item_manager_assign_ids(int base_id);
int terraria_item_id_get_count(void);
void item_manager_forget(terraria_item_handle_t *entry);

#ifdef __cplusplus
}
#endif
#endif
