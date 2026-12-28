/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_ITEM_MANAGER_H
#define TEFKERNEL_CORE_ITEM_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_item_handle_t terraria_item_handle_t;

DEFINE_FUNCTION(bool, terraria_item_manager_register_item, terraria_item_handle_t* item_handle)

DEFINE_FUNCTION(bool, terraria_item_manager_unregister_item_by_id, int runtime_id)

DEFINE_FUNCTION(bool, terraria_item_manager_unregister_item, terraria_item_handle_t* item_handle)

DEFINE_FUNCTION(terraria_item_handle_t*, terraria_item_manager_get_item, int runtime_id)

DEFINE_FUNCTION(tefstd_vector_t*, terraria_item_manager_get_items)

#ifdef __cplusplus
}
#endif
#endif
