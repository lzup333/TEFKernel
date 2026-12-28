/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "internal/terraria/core/keybind_manager.h"

#include <string.h>

keybind_entry_t g_entries[KEYBIND_MAX_ENTRIES];

keybind_entry_t *keybind_find_entry(const terraria_keybind_scope_t *scope, const char *id) {
    if (!scope || !scope->modloader_id || !scope->mod_id || !id)
        return NULL;
    for (int i = 0; i < KEYBIND_MAX_ENTRIES; ++i) {
        keybind_entry_t *entry = &g_entries[i];
        if (entry->used && strcmp(entry->modloader_id, scope->modloader_id) == 0 &&
            strcmp(entry->mod_id, scope->mod_id) == 0 && strcmp(entry->id, id) == 0)
            return entry;
    }
    return NULL;
}

bool keybind_valid_id(const char *value) {
    if (!value || !value[0] || strlen(value) > KEYBIND_MAX_ID)
        return false;
    for (const char *p = value; *p; ++p) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    }
    return true;
}

keybind_entry_t *keybind_free_entry(void) {
    for (int i = 0; i < KEYBIND_MAX_ENTRIES; ++i)
        if (!g_entries[i].used)
            return &g_entries[i];
    return NULL;
}

keybind_entry_t *keybind_add_entry(const terraria_keybind_desc_t *desc,
                                    const char *default_key) {
    const char *name = desc->name && desc->name[0] ? desc->name : desc->id;
    for (int i = 0; i < KEYBIND_MAX_ENTRIES; ++i)
        if (g_entries[i].used && strcmp(g_entries[i].name, name) == 0)
            return NULL;
    keybind_entry_t *entry = keybind_free_entry();
    if (!entry)
        return NULL;
    *entry = (keybind_entry_t){0};
    entry->used = true;
    entry->enabled = desc->enabled;
    strcpy(entry->modloader_id, desc->scope.modloader_id);
    strcpy(entry->mod_id, desc->scope.mod_id);
    strcpy(entry->id, desc->id);
    strcpy(entry->name, name);
    strcpy(entry->default_key, default_key);
    entry->on_press = desc->on_press;
    entry->on_release = desc->on_release;
    entry->user = desc->user;
    return entry;
}
