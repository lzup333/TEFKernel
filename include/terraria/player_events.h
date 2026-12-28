/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 lzup
 */
#ifndef TEFKERNEL_PLAYER_EVENTS_H
#define TEFKERNEL_PLAYER_EVENTS_H

#include <stdbool.h>
#include "../tef_api.h"
#include "../patchlib/type.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TERRARIA_PLAYER_HURT,
    TERRARIA_PLAYER_DEATH,
    TERRARIA_PLAYER_RESPAWN
} terraria_player_event_t;

/* 玩家句柄仅在回调期间有效；伤害为实际受伤值或死亡传入值。 */
typedef void (*terraria_player_event_fn)(terraria_player_event_t event, patch_handle_t player, double damage);
DEFINE_FUNCTION(bool, terraria_player_event_register, terraria_player_event_t event, terraria_player_event_fn callback)
DEFINE_FUNCTION(void, terraria_player_event_unregister, terraria_player_event_t event, terraria_player_event_fn callback)

#ifdef __cplusplus
}
#endif
#endif
