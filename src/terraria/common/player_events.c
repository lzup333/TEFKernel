/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (c) 2026 lzup
 */
#include "terraria/player_events.h"
#include "patchlib/method.h"
#include "patchlib/field.h"
#include <stdlib.h>

typedef struct listener {
    terraria_player_event_t event;
    terraria_player_event_fn callback;
    struct listener *next;
} listener;

static listener *listeners;
static patch_hook_id_t hooks[] = {PATCH_HOOK_INVALID_ID, PATCH_HOOK_INVALID_ID, PATCH_HOOK_INVALID_ID};
static patch_handle_t dead_field, god_field;

static void notify(terraria_player_event_t event, patch_handle_t player, double damage) {
    for (listener *entry = listeners; entry; entry = entry->next)
        if (entry->event == event) entry->callback(event, player, damage);
}

static void hurt_postfix(patch_handle_t player, void **args, void *result, const patch_method_signature_t *sig) {
    (void)args; (void)sig;
    if (result && *(double *)result > 0) notify(TERRARIA_PLAYER_HURT, player, *(double *)result);
}

static bool death_prefix(patch_handle_t player, void **args, const patch_method_signature_t *sig, void *result) {
    (void)result; (void)sig;
    bool dead = false, god = false;
    patchlib_field_get_value(dead_field, player, &dead);
    patchlib_field_get_value(god_field, player, &god);
    if (!dead && !god && args && args[1])
        notify(TERRARIA_PLAYER_DEATH, player, *(double *)args[1]);
    return false;
}

static void spawn_postfix(patch_handle_t player, void **args, void *result, const patch_method_signature_t *sig) {
    (void)result; (void)sig;
    if (args && args[0] && *(int *)args[0] == 0)
        notify(TERRARIA_PLAYER_RESPAWN, player, 0);
}

bool terraria_player_event_register(terraria_player_event_t event, terraria_player_event_fn callback) {
    if (event < TERRARIA_PLAYER_HURT || event > TERRARIA_PLAYER_RESPAWN || !callback) return false;
    for (listener *entry = listeners; entry; entry = entry->next)
        if (entry->event == event && entry->callback == callback) return true;
    if (hooks[event] == PATCH_HOOK_INVALID_ID) {
        const char *names[] = {"Hurt", "KillMe", "Spawn"};
        const int counts[] = {8, 4, 1};
        patch_handle_t player = patchlib_type_get_type("Terraria", "Player");
        if (!patchlib_is_valid(player)) return false;
        patch_handle_t method = patchlib_type_get_method_by_param_count(player, names[event], counts[event]);
        if (event == TERRARIA_PLAYER_DEATH) {
            dead_field = patchlib_type_get_field(player, "dead");
            god_field = patchlib_type_get_field(player, "creativeGodMode");
        }
        if (patchlib_is_valid(method) && (event != TERRARIA_PLAYER_DEATH ||
            (patchlib_is_valid(dead_field) && patchlib_is_valid(god_field)))) {
            prefix_callback_t prefix = event == TERRARIA_PLAYER_DEATH ? death_prefix : NULL;
            postfix_callback_t postfix = event == TERRARIA_PLAYER_HURT ? hurt_postfix :
                                          event == TERRARIA_PLAYER_RESPAWN ? spawn_postfix : NULL;
            hooks[event] = patchlib_install_prepost_hook(method, prefix, postfix);
        }
        patchlib_free(method);
        patchlib_free(player);
        if (hooks[event] == PATCH_HOOK_INVALID_ID) {
            if (event == TERRARIA_PLAYER_DEATH) {
                patchlib_free(dead_field); patchlib_free(god_field);
                dead_field = god_field = PATCH_NULL;
            }
            return false;
        }
    }
    listener *entry = malloc(sizeof(*entry));
    if (!entry) return false;
    *entry = (listener){event, callback, listeners};
    listeners = entry;
    return true;
}

void terraria_player_event_unregister(terraria_player_event_t event, terraria_player_event_fn callback) {
    for (listener **it = &listeners; *it; it = &(*it)->next) {
        if ((*it)->event == event && (*it)->callback == callback) {
            listener *old = *it;
            *it = old->next;
            free(old);
            break;
        }
    }
    for (listener *it = listeners; it; it = it->next) if (it->event == event) return;
    if (event < TERRARIA_PLAYER_HURT || event > TERRARIA_PLAYER_RESPAWN) return;
    if (hooks[event] != PATCH_HOOK_INVALID_ID) patchlib_uninstall_hook(hooks[event]);
    hooks[event] = PATCH_HOOK_INVALID_ID;
    if (event == TERRARIA_PLAYER_DEATH) {
        patchlib_free(dead_field); patchlib_free(god_field);
        dead_field = god_field = PATCH_NULL;
    }
}
