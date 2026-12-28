/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef TEFKERNEL_INTERNAL_CORE_KEYBIND_MANAGER_H
#define TEFKERNEL_INTERNAL_CORE_KEYBIND_MANAGER_H

#include "terraria/wrapper/keybind_manager.h"
#include "patchlib/type.h"

#define KEYBIND_MAX_ENTRIES 128
#define KEYBIND_MAX_ID 64
#define KEYBIND_MAX_NAME 128
#define KEYBIND_MAX_STORED 256

typedef struct {
    bool used;
    bool enabled;
    char modloader_id[KEYBIND_MAX_ID + 1];
    char mod_id[KEYBIND_MAX_ID + 1];
    char id[KEYBIND_MAX_ID + 1];
    char name[KEYBIND_MAX_NAME + 1];
    char default_key[KEYBIND_MAX_STORED + 1];
    terraria_keybind_callback_t on_press;
    terraria_keybind_callback_t on_release;
    void *user;
    patch_handle_t trigger;
    bool down, pressed, released;
} keybind_entry_t;

extern keybind_entry_t g_entries[KEYBIND_MAX_ENTRIES];
keybind_entry_t *keybind_find_entry(const terraria_keybind_scope_t *scope, const char *id);
bool keybind_valid_id(const char *id);
keybind_entry_t *keybind_free_entry(void);
keybind_entry_t *keybind_add_entry(const terraria_keybind_desc_t *desc,
                                   const char *default_key);

#endif
