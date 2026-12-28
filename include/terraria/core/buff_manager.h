/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CORE_BUFF_MANAGER_H
#define TEFKERNEL_CORE_BUFF_MANAGER_H

#include <stdbool.h>
#include "../../tef_api.h"
#include "../../tefstd/vector.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_buff_handle_t terraria_buff_handle_t;

DEFINE_FUNCTION(bool, terraria_buff_manager_register_buff,
                terraria_buff_handle_t* buff_handle)

DEFINE_FUNCTION(bool, terraria_buff_manager_unregister_buff_by_id, int runtime_id)

DEFINE_FUNCTION(bool, terraria_buff_manager_unregister_buff, terraria_buff_handle_t* buff_handle)

DEFINE_FUNCTION(terraria_buff_handle_t*, terraria_buff_manager_get_buff, int runtime_id)

DEFINE_FUNCTION(tefstd_vector_t*, terraria_buff_manager_get_buffs)

DEFINE_FUNCTION(terraria_buff_handle_t*, terraria_buff_manager_find_buff,
                const char* loader, const char* mod, const char* name)

#ifdef __cplusplus
}
#endif
#endif
