#include "internal/terraria/item_drop_net.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "internal/terraria/core/item_instance_data.h"
#include "internal/terraria/core/item_manager.h"
#include "internal/terraria/netmanager.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/struct/array.h"
#include "terraria/netmanager.h"

static void tef_item_drop_data_copy(patch_handle_t target, int type, int stack, int prefix);

enum { SPAWN_SLOT = 400, HEADER = 6, LIMIT = TEF_ITEM_INSTANCE_DATA_MAX + HEADER };
static const char owner_id[] = "tefkernel";
static const char channel_id[] = "item_drop_v1";
typedef struct { unsigned slot, type, stack, prefix; } drop_identity_t;
typedef struct {
    drop_identity_t id;
    size_t size;
    uint8_t bytes[];
} drop_payload_t;

static drop_payload_t *pending[255];
static _Thread_local drop_payload_t *receiving;
static drop_identity_t client_update;
static bool client_update_valid;

static unsigned read16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }
static void write16(uint8_t *p, unsigned value) { p[0] = (uint8_t)value; p[1] = (uint8_t)(value >> 8); }

static bool same_item(drop_identity_t a, drop_identity_t b) {
    return a.slot == b.slot && a.type == b.type && a.stack == b.stack && a.prefix == b.prefix;
}

static bool supported_item(unsigned type) {
    const int base = terraria_item_id_get_count();
    return base > 0 && type > 0 && (type < (unsigned)base || terraria_item_manager_get_item((int)type));
}

static bool vanilla_identity(const void *packet, size_t size, drop_identity_t *id) {
    const uint8_t *p = packet;
    if (!p || size < 25 || (p[0] != 21 && p[0] != 90)) return false;
    *id = (drop_identity_t){read16(p + 1), read16(p + 23), read16(p + 19), p[21]};
    return id->slot <= SPAWN_SLOT && id->stack == 1 && supported_item(id->type);
}

static patch_handle_t world_item(unsigned slot, drop_identity_t *id) {
    static patch_handle_t items, inner, type, stack, prefix;
    if (slot > SPAWN_SLOT) return PATCH_NULL;
    if (!items || !inner || !type || !stack || !prefix) {
        const patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
        const patch_handle_t world = patchlib_type_get_type("Terraria", "WorldItem");
        const patch_handle_t item = patchlib_type_get_type("Terraria", "Item");
        if (main && !items) items = patchlib_type_get_field(main, "item");
        if (world && !inner) inner = patchlib_type_get_field(world, "inner");
        if (item) {
            if (!type) type = patchlib_type_get_field(item, "type");
            if (!stack) stack = patchlib_type_get_field(item, "stack");
            if (!prefix) prefix = patchlib_type_get_field(item, "prefix");
        }
        if (!items || !inner || !type || !stack || !prefix) return PATCH_NULL;
    }
    patch_handle_t list = PATCH_NULL, entity = PATCH_NULL, item = PATCH_NULL;
    patchlib_field_get_value(items, PATCH_NULL, &list);
    if (!list || slot >= patchlib_array_length(list) || !patchlib_array_at(list, slot, &entity) || !entity)
        return PATCH_NULL;
    patchlib_field_get_value(inner, entity, &item);
    if (!item) return PATCH_NULL;
    int t = 0, s = 0;
    uint8_t p = 0;
    patchlib_field_get_value(type, item, &t);
    patchlib_field_get_value(stack, item, &s);
    patchlib_field_get_value(prefix, item, &p);
    if (s != 1 || t <= 0 || !supported_item((unsigned)t)) return PATCH_NULL;
    *id = (drop_identity_t){slot, (unsigned)t, (unsigned)s, p};
    return item;
}

bool tef_item_drop_net_receive(const char *owner, const char *channel, const void *data, size_t size, int sender) {
    if (strcmp(owner, owner_id) || strcmp(channel, channel_id)) return false;
    if (!data || size <= HEADER || size > LIMIT) return true;
    const uint8_t *p = data;
    const drop_identity_t id = {read16(p), read16(p + 2), p[4], p[5]};
    if (id.stack != 1 || !supported_item(id.type)) return true;
    const int mode = terraria_net_mode();
    if (mode == 2) {
        if (id.slot != SPAWN_SLOT || sender < 0 || sender >= 255
            || terraria_netmanager_client_connections[sender] != CONNECTION_TYPE_TEFKERNEL) return true;
        drop_payload_t *entry = malloc(sizeof(*entry) + size - HEADER);
        if (!entry) return true;
        entry->id = id;
        entry->size = size - HEADER;
        memcpy(entry->bytes, p + HEADER, entry->size);
        free(pending[sender]);
        pending[sender] = entry;
    } else if (mode == 1 && sender == -1 && id.slot < SPAWN_SLOT && client_update_valid
               && same_item(id, client_update)) {
        client_update_valid = false;
        drop_identity_t actual = {0};
        const patch_handle_t item = world_item(id.slot, &actual);
        if (item && same_item(id, actual)) tef_item_instance_data_set(item, p + HEADER, size - HEADER);
    }
    return true;
}

void tef_item_drop_net_before_vanilla(int sender, const void *packet, size_t size) {
    if (sender < 0 || sender >= 255 || terraria_net_mode() != 2) return;
    drop_payload_t *entry = pending[sender];
    pending[sender] = NULL;
    if (!entry) return;
    drop_identity_t id;
    if (!receiving && vanilla_identity(packet, size, &id) && ((const uint8_t *)packet)[0] == 21
        && same_item(id, entry->id)) receiving = entry;
    else free(entry);
}

void tef_item_drop_net_after_vanilla(const void *packet, size_t size) {
    free(receiving);
    receiving = NULL;
    if (terraria_net_mode() == 1) {
        client_update_valid = vanilla_identity(packet, size, &client_update) && client_update.slot < SPAWN_SLOT;
        if (client_update_valid) {
            drop_identity_t actual = {0};
            const patch_handle_t item = world_item(client_update.slot, &actual);
            if (item && same_item(client_update, actual)) tef_item_instance_data_set(item, NULL, 0);
        }
    }
}

void tef_item_drop_net_attach_spawn(int index, int type, int stack, patch_handle_t item) {
    if (!receiving || index < 0 || index >= SPAWN_SLOT || type != (int)receiving->id.type
        || stack != (int)receiving->id.stack || !item) return;
    if (tef_item_instance_data_set(item, receiving->bytes, receiving->size)) {
        free(receiving);
        receiving = NULL;
    }
}

void tef_item_drop_net_send(int index, int recipient, int ignore) {
    const int mode = terraria_net_mode();
    if ((mode != 1 && mode != 2) || index < 0 || (mode == 1 ? index != SPAWN_SLOT : index >= SPAWN_SLOT)) return;
    drop_identity_t id = {0};
    const patch_handle_t item = world_item((unsigned)index, &id);
    if (!item) return;
    tef_item_drop_data_copy(item, (int)id.type, (int)id.stack, (int)id.prefix);
    size_t size;
    uint8_t *buffer = tef_instance_snapshot(item, -1, 0, HEADER, &size);
    if (!buffer || !size) { free(buffer); return; }
    write16(buffer, id.slot);
    write16(buffer + 2, id.type);
    buffer[4] = (uint8_t)id.stack;
    buffer[5] = (uint8_t)id.prefix;
    if (mode == 1) {
        terraria_net_send_mod_message(owner_id, channel_id, buffer, (int)(size + HEADER));
        free(buffer);
        return;
    }
    for (int i = 0; i < 255; ++i) {
        if ((recipient < 0 || i == recipient) && i != ignore
            && terraria_netmanager_client_connections[i] == CONNECTION_TYPE_TEFKERNEL)
            terraria_net_reply_mod_message(i, owner_id, channel_id, buffer, (int)(size + HEADER));
    }
    free(buffer);
}

/* 掉落时从来源物品继承实例数据。 */
static patch_handle_t held_item, world_items, world_inner, item_type, item_stack, item_prefix;
typedef struct { patch_handle_t player, source; bool copied; } drop_scope_t;
static _Thread_local drop_scope_t scopes[8];
static _Thread_local size_t depth;

static bool begin_drop(patch_handle_t player, void **args, const patch_method_signature_t *signature, void *result) {
    (void)args; (void)signature; (void)result;
    ++depth;
    if (depth <= sizeof(scopes) / sizeof(scopes[0])) scopes[depth - 1] = (drop_scope_t){.player = player};
    return false;
}

static bool begin_death_drop(patch_handle_t player, void **args, const patch_method_signature_t *signature,
                             void *result) {
    begin_drop(PATCH_NULL, args, signature, result);
    if (depth <= sizeof(scopes) / sizeof(scopes[0]) && args && args[1])
        scopes[depth - 1].source = *(patch_handle_t *)args[1];
    (void)player;
    return false;
}

static void end_drop(patch_handle_t player, void **args, void *result, const patch_method_signature_t *signature) {
    (void)player; (void)args; (void)result; (void)signature;
    if (depth) --depth;
}

static bool matches(patch_handle_t item, int type, int stack, int prefix) {
    if (!item) return false;
    int actual_type = 0, actual_stack = 0;
    unsigned char actual_prefix = 0;
    patchlib_field_get_value(item_type, item, &actual_type);
    patchlib_field_get_value(item_stack, item, &actual_stack);
    patchlib_field_get_value(item_prefix, item, &actual_prefix);
    return actual_type == type && actual_stack == stack && actual_prefix == prefix;
}

static void tef_item_drop_data_copy(patch_handle_t target, int type, int stack, int prefix) {
    if (!depth || depth > sizeof(scopes) / sizeof(scopes[0]) || stack != 1) return;
    drop_scope_t *scope = &scopes[depth - 1];
    if (scope->copied) return;
    patch_handle_t source = scope->source;
    if (!source && (!scope->player || !patchlib_method_invoke_args(held_item, scope->player, &source, NULL)))
        return;
    if (target == source || !matches(source, type, stack, prefix) || !matches(target, type, stack, prefix))
        return;
    if (tef_item_instance_data_get(source, NULL, 0))
        scope->copied = tef_item_instance_data_copy(target, source);
}

static void spawned_item(patch_handle_t instance, void **args, void *result, const patch_method_signature_t *signature) {
    (void)instance; (void)signature;
    if (!result || !args || !args[2] || !args[3] || !args[4]) return;
    const bool local_drop = depth && depth <= sizeof(scopes) / sizeof(scopes[0]);
    const int mode = terraria_net_mode();
    if (!local_drop && mode != 2) return;
    const int index = *(const int *)result;
    const int type = *(const int *)args[2], stack = *(const int *)args[3], prefix = *(const int *)args[4];
    if (index < 0 || index > (mode == 1 ? 400 : 399) || stack != 1) return;
    patch_handle_t list = PATCH_NULL, world = PATCH_NULL, target = PATCH_NULL;
    patchlib_field_get_value(world_items, PATCH_NULL, &list);
    if (!list || (size_t)index >= patchlib_array_length(list)
        || !patchlib_array_at(list, (size_t)index, &world) || !world) return;
    patchlib_field_get_value(world_inner, world, &target);
    if (mode == 2) tef_item_drop_net_attach_spawn(index, type, stack, target);
    tef_item_drop_data_copy(target, type, stack, prefix);
}

void tef_item_drop_data_install(patch_handle_t item) {
    patch_handle_t player = patchlib_type_get_type("Terraria", "Player");
    patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t world = patchlib_type_get_type("Terraria", "WorldItem");
    patch_handle_t drop = player ? patchlib_type_get_method_by_param_count(player, "DropSelectedItem", 0) : PATCH_NULL;
    patch_handle_t death_drop = player ? patchlib_type_get_method_by_param_count(player, "TryDroppingSingleItem", 3) : PATCH_NULL;
    const char *names[] = {"source", "center", "type", "stack", "prefix", "ownership", "velocity", "modifier", "noBroadcast"};
    patch_handle_t spawn = patchlib_type_get_method_by_param_names(item, "NewItem", 9, names);
    held_item = player ? patchlib_type_get_method_by_param_count(player, "get_HeldItem", 0) : PATCH_NULL;
    world_items = main ? patchlib_type_get_field(main, "item") : PATCH_NULL;
    world_inner = world ? patchlib_type_get_field(world, "inner") : PATCH_NULL;
    item_type = patchlib_type_get_field(item, "type");
    item_stack = patchlib_type_get_field(item, "stack");
    item_prefix = patchlib_type_get_field(item, "prefix");
    if (drop && spawn && held_item && world_items && world_inner && item_type && item_stack && item_prefix) {
        const patch_hook_id_t hook = patchlib_install_prepost_hook(spawn, NULL, spawned_item);
        if (hook != PATCH_HOOK_INVALID_ID) {
            const patch_hook_id_t selected = patchlib_install_prepost_hook(drop, begin_drop, end_drop);
            const patch_hook_id_t death = death_drop ? patchlib_install_prepost_hook(death_drop, begin_death_drop, end_drop)
                                                     : PATCH_HOOK_INVALID_ID;
            if (selected == PATCH_HOOK_INVALID_ID && death == PATCH_HOOK_INVALID_ID)
                patchlib_uninstall_hook(hook);
        }
    }
    patchlib_free(spawn);
    patchlib_free(drop);
    patchlib_free(death_drop);
    patchlib_free(world);
    patchlib_free(main);
    patchlib_free(player);
}
