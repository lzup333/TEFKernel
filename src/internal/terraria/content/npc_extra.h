#ifndef TEFKERNEL_NPC_EXTRA_H
#define TEFKERNEL_NPC_EXTRA_H

#include "terraria/content/npc_manager.h"
#include "internal/terraria/save/tef_save_format.h"

void npc_extra_init(void);
void npc_extra_install_world_hooks(void);
void npc_extra_destroy(void);
void npc_extra_apply_defaults(terraria_npc_handle_t *npc, patch_handle_t instance);
void npc_extra_ai_post(terraria_npc_handle_t *npc, patch_handle_t instance);
void npc_extra_resize(int base, int total);
bool npc_extra_spawn_allowed(const terraria_npc_handle_t *npc);
void npc_extra_forget(terraria_npc_handle_t *npc);
void npc_extra_write_rescued_seg(tef_save_wbuf_t *seg);

#endif
