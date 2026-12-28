/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_PREFIX_MANAGER_H
#define TEFKERNEL_CORE_PREFIX_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_prefix_handle_t terraria_prefix_handle_t;

DEFINE_FUNCTION(bool, terraria_prefix_manager_register_prefix,
                terraria_prefix_handle_t *prefix_handle)

DEFINE_FUNCTION(bool, terraria_prefix_manager_unregister_prefix_by_id, int runtime_id)

DEFINE_FUNCTION(bool, terraria_prefix_manager_unregister_prefix,
                terraria_prefix_handle_t *prefix_handle)

DEFINE_FUNCTION(terraria_prefix_handle_t*, terraria_prefix_manager_get_prefix, int runtime_id)

DEFINE_FUNCTION(tefstd_vector_t*, terraria_prefix_manager_get_prefixes)

DEFINE_FUNCTION(terraria_prefix_handle_t*, terraria_prefix_manager_find_prefix,
                const char* loader, const char* mod, const char* name)

#ifdef __cplusplus
}
#endif
#endif
