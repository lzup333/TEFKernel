/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CONTROL_H
#define TEFKERNEL_CONTROL_H

typedef struct {
    const char *modloader_id;
    const char *mod_id;
} terraria_mod_scope_t;

typedef terraria_mod_scope_t terraria_control_scope_t;

typedef void (*terraria_control_callback_t)(const terraria_control_scope_t *scope,
                                           const char *id, void *user);
#endif
