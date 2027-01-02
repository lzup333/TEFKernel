#include "internal/terraria/chest_instance_net.h"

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

static const char owner_id[] = "tefkernel";
static const char channel_id[] = "chest_instance_v1";
enum { HEADER_SIZE = 8, MAX_PACKET = HEADER_SIZE + TEF_ITEM_INSTANCE_DATA_MAX };
static patch_handle_t chest_array, chest_items, player_array, player_chest, player_active, refresh_slot;
static struct { uint16_t chest; uint8_t slot; bool valid; } pending[255];

static void resolve(void) {
    if (chest_array && chest_items && player_array && player_chest && player_active && refresh_slot) return;
    const patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
    const patch_handle_t chest = patchlib_type_get_type("Terraria", "Chest");
    const patch_handle_t player = patchlib_type_get_type("Terraria", "Player");
    const patch_handle_t storage = patchlib_type_get_type("Terraria", "InventoryStorage");
    if (main && !chest_array) chest_array = patchlib_type_get_field(main, "chest");
    if (main && !player_array) player_array = patchlib_type_get_field(main, "player");
    if (chest && !chest_items) chest_items = patchlib_type_get_field(chest, "item");
    if (player && !player_chest) player_chest = patchlib_type_get_field(player, "chest");
    if (player && !player_active) player_active = patchlib_type_get_field(player, "active");
    if (storage && !refresh_slot)
        refresh_slot = patchlib_type_get_method_by_param_count(storage, "SyncChestItemUpdateToStorage", 2);
    patchlib_free(main);
    patchlib_free(chest);
    patchlib_free(player);
    patchlib_free(storage);
}

static patch_handle_t at(patch_handle_t array, int index) {
    patch_handle_t value = PATCH_NULL;
    if (array && index >= 0 && (size_t)index < patchlib_array_length(array))
        patchlib_array_at(array, (size_t)index, &value);
    return value;
}

static patch_handle_t chest_slot(int index, int slot, uint8_t item[6]) {
    if (!chest_array || !chest_items || slot < 0) return PATCH_NULL;
    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(chest_array, PATCH_NULL, &array);
    patch_handle_t chest = at(array, index);
    if (!chest) return PATCH_NULL;
    patch_handle_t items = PATCH_NULL;
    patchlib_field_get_value(chest_items, chest, &items);
    if (!items || (size_t)slot >= patchlib_array_length(items) || patchlib_array_element_size(items) != 6
        || !patchlib_array_at(items, (size_t)slot, item)) return PATCH_NULL;
    return chest;
}

static bool player_uses_chest(patch_handle_t players, int player_index, int index) {
    if (!player_chest || !player_active) return false;
    const patch_handle_t player = at(players, player_index);
    if (!player) return false;
    int current = -1;
    bool active = false;
    patchlib_field_get_value(player_active, player, &active);
    patchlib_field_get_value(player_chest, player, &current);
    return active && current == index;
}

static unsigned read16(const uint8_t *bytes) { return bytes[0] | ((unsigned)bytes[1] << 8); }
static void write16(uint8_t *bytes, unsigned value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

static bool supports_payload(int type, unsigned stack) {
    const int base = terraria_item_id_get_count();
    if (type <= 0 || base <= 0 || !stack) return false;
    return type < base ? stack == 1 : terraria_item_manager_get_item(type) != NULL;
}

static void refresh_storage(int index, int slot) {
    if (refresh_slot) {
        void *args[] = {&index, &slot};
        patchlib_method_invoke_args(refresh_slot, PATCH_NULL, NULL, args);
    }
}

void tef_chest_instance_net_note_update(int sender, const void *packet, size_t size) {
    const int mode = terraria_net_mode();
    if (mode == 2 && (sender < 0 || sender >= 255)) return;
    if (mode != 1 && mode != 2) return;
    if (mode == 2) pending[sender].valid = false;
    const uint8_t *bytes = packet;
    if (!bytes || size < 9 || bytes[0] != 32) return;
    const int index = (int)read16(bytes + 1), slot = bytes[3];
    resolve();
    if (mode == 2) {
        patch_handle_t players = PATCH_NULL;
        if (!player_array) return;
        patchlib_field_get_value(player_array, PATCH_NULL, &players);
        if (!player_uses_chest(players, sender, index)) return;
        pending[sender].chest = (uint16_t)index;
        pending[sender].slot = (uint8_t)slot;
        pending[sender].valid = true;
    }
    uint8_t item[6];
    patch_handle_t chest = chest_slot(index, slot, item);
    if (!chest) return;
    const int type = (int)read16(item);
    if (type > 0 && type < terraria_item_id_get_count()
        && tef_chest_slot_data_get(chest, slot, type, NULL, 0)
        && tef_chest_slot_data_set(chest, slot, type, NULL, 0))
        refresh_storage(index, slot);
}

bool tef_chest_instance_net_receive(const char *owner, const char *channel,
                                    const void *data, size_t size, int sender) {
    if (strcmp(owner, owner_id) || strcmp(channel, channel_id)) return false;
    if (!data || size < HEADER_SIZE || size > MAX_PACKET) return true;
    const uint8_t *bytes = data;
    int index = (int)read16(bytes);
    int slot = bytes[2];
    const int type = (int)read16(bytes + 3);
    const int mode = terraria_net_mode();
    if (!supports_payload(type, read16(bytes + 5))) return true;
    resolve();
    patch_handle_t players = PATCH_NULL;
    if (mode == 2) {
        if (sender < 0 || sender >= 255 || !player_array
            || terraria_netmanager_client_connections[sender] != CONNECTION_TYPE_TEFKERNEL) return true;
        const bool matches = pending[sender].valid && pending[sender].chest == index && pending[sender].slot == slot;
        pending[sender].valid = false;
        if (!matches) return true;
        patchlib_field_get_value(player_array, PATCH_NULL, &players);
        if (!player_uses_chest(players, sender, index)) return true;
    } else if (mode != 1 || sender != -1) return true;
    uint8_t item[6];
    patch_handle_t chest = chest_slot(index, slot, item);
    if (!chest || memcmp(item, bytes + 3, 5) || read16(item + 2) == 0) return true;
    if (!tef_chest_slot_data_set(chest, slot, type, bytes + HEADER_SIZE, size - HEADER_SIZE)) return true;
    refresh_storage(index, slot);
    if (mode == 2) {
        for (int i = 0; i < 255; ++i) {
            if (i != sender && terraria_netmanager_client_connections[i] == CONNECTION_TYPE_TEFKERNEL
                && player_uses_chest(players, i, index))
                terraria_net_reply_mod_message(i, owner_id, channel_id, data, (int)size);
        }
    }
    return true;
}

void tef_chest_instance_net_after_send(int index, float slot_value, int recipient) {
    const int mode = terraria_net_mode();
    if ((mode != 1 && mode != 2) || index < 0 || index > UINT16_MAX
        || !(slot_value >= 0 && slot_value <= UINT8_MAX)) return;
    if (mode == 2 && (recipient < 0 || recipient >= 255
        || terraria_netmanager_client_connections[recipient] != CONNECTION_TYPE_TEFKERNEL)) return;
    const int slot = (int)slot_value;
    if ((float)slot != slot_value) return;
    resolve();
    uint8_t item[6];
    const patch_handle_t chest = chest_slot(index, slot, item);
    if (!chest) return;
    const int type = (int)read16(item);
    if (!supports_payload(type, read16(item + 2))) return;
    size_t size;
    uint8_t *payload = tef_instance_snapshot(chest, slot, type, HEADER_SIZE, &size);
    if (!payload) return;
    if (!size && type < terraria_item_id_get_count()) { free(payload); return; }
    write16(payload, (unsigned)index);
    payload[2] = (uint8_t)slot;
    memcpy(payload + 3, item, 5);
    if (mode == 1)
        terraria_net_send_mod_message(owner_id, channel_id, payload, (int)(size + HEADER_SIZE));
    else
        terraria_net_reply_mod_message(recipient, owner_id, channel_id, payload, (int)(size + HEADER_SIZE));
    free(payload);
}
