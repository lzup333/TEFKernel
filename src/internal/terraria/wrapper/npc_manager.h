/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_WRAPPER_NPC_MANAGER_H
#define TEFKERNEL_INTERNAL_WRAPPER_NPC_MANAGER_H

#include "terraria/wrapper/npc_manager.h"
#include "internal/terraria/core/npc_manager.h"
#include "internal/terraria/core/save/tef_save_format.h"

void terraria_npc_manager_init(void);
void terraria_npc_manager_destroy(void);
void terraria_npc_manager_resize(void);
bool terraria_npc_manager_ensure_town_rooms(int total);
void terraria_npc_manager_init_texture2d(void);
void terraria_npc_manager_init_localized_text(void);
void terraria_npc_manager_init_static_once(void);

void npc_difficulty_apply(terraria_npc_handle_t *npc, patch_handle_t instance,
                          const unsigned char *spawn_params);
void npc_difficulty_forget(terraria_npc_handle_t *npc);
void npc_difficulty_destroy(void);

void npc_town_init(void);
void npc_town_resize_candidates(int vanilla_count, int total);
void npc_town_sync_attack_sets(int total);
bool npc_town_attack_stats(terraria_npc_handle_t *npc, terraria_npc_town_attack_t *out);
void npc_town_destroy(void);
void npc_town_forget(terraria_npc_handle_t *npc);
void npc_town_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance);
void npc_extra_init(void);
void npc_extra_install_world_hooks(void);
void npc_extra_destroy(void);
void npc_extra_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance);
void npc_extra_ai_post(terraria_npc_handle_t *npc, patch_handle_t instance);
void npc_extra_resize(int base, int total);
bool npc_extra_spawn_allowed(const terraria_npc_handle_t *npc);
void npc_extra_forget(terraria_npc_handle_t *npc);
void npc_extra_write_rescued_seg(tef_save_wbuf_t *seg);
void npc_manager_forget(terraria_npc_handle_t *npc);

#endif
