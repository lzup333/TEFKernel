#include "internal/terraria/core/item_instance_data.h"

#include <stdlib.h>
#if defined(__ANDROID__)
#include <limits.h>
#include <string.h>
#include <threads.h>
#include "patchlib/field.h"
#include "patchlib/il2cpp_api.h"
#include "patchlib/method.h"
#include "patchlib/struct/array.h"
#include "internal/terraria/core/item_manager.h"
#include "internal/patchlib/android_array.h"
#include "internal/terraria/item_drop_net.h"

typedef struct item_data_entry {
    struct item_data_entry *next;
    void *weak_item;
    int slot;
    int type;
    size_t size;
    unsigned char bytes[];
} item_data_entry_t;

static item_data_entry_t *entries;
static once_flag init_lock_once = ONCE_FLAG_INIT;
static mtx_t entries_lock;
static bool entries_lock_ready;
static bool hooks_ready;
static patch_handle_t field_type, field_stack;
static patch_handle_t storage_chest, storage_items, chest_capacity, chest_items;
static patch_handle_t quickstack_inventory;
static size_t quickstack_chest_offset;
typedef struct { patch_handle_t chest, array; } chest_sort_scope_t;
static _Thread_local chest_sort_scope_t sort_scopes[8];
static _Thread_local size_t sort_depth;

static void init_lock(void) { entries_lock_ready = mtx_init(&entries_lock, mtx_plain) == thrd_success; }

static void remove_entry(item_data_entry_t **link) {
    item_data_entry_t *entry = *link;
    *link = entry->next;
    il2cpp_gchandle_free(entry->weak_item);
    free(entry);
}

static item_data_entry_t **find_entry(patch_handle_t item, int slot) {
    item_data_entry_t **link = &entries;
    while (*link) {
        void *target = il2cpp_gchandle_get_target((*link)->weak_item);
        if (!target) remove_entry(link);
        else if (target == item && (*link)->slot == slot) break;
        else link = &(*link)->next;
    }
    return link;
}

static size_t read_entry(patch_handle_t item, int slot, int type, void *data, size_t capacity) {
    if (!item || !il2cpp_gchandle_get_target) return 0;
    call_once(&init_lock_once, init_lock);
    if (!entries_lock_ready) return 0;
    mtx_lock(&entries_lock);
    item_data_entry_t *entry = *find_entry(item, slot);
    const size_t size = entry && entry->type == type && (!data || entry->size <= capacity) ? entry->size : 0;
    if (data && size) memcpy(data, entry->bytes, size);
    mtx_unlock(&entries_lock);
    return size;
}

unsigned char *tef_instance_snapshot(patch_handle_t object, int slot, int type, size_t prefix, size_t *size) {
    *size = 0;
    if (!object || !il2cpp_gchandle_get_target) return NULL;
    call_once(&init_lock_once, init_lock);
    if (!entries_lock_ready) return NULL;
    mtx_lock(&entries_lock);
    const item_data_entry_t *entry = *find_entry(object, slot);
    if (entry && entry->type == type) *size = entry->size;
    unsigned char *bytes = NULL;
    if (prefix <= SIZE_MAX - *size && (prefix || *size)) bytes = malloc(prefix + *size);
    if (bytes && *size) memcpy(bytes + prefix, entry->bytes, *size);
    mtx_unlock(&entries_lock);
    return bytes;
}

static bool write_entry(patch_handle_t item, int slot, int type, const void *data, size_t size) {
    if (!item || size > TEF_ITEM_INSTANCE_DATA_MAX || (size && !data)
        || !il2cpp_gchandle_new_weakref || !il2cpp_gchandle_get_target || !il2cpp_gchandle_free) return false;
    call_once(&init_lock_once, init_lock);
    if (!entries_lock_ready) return false;
    mtx_lock(&entries_lock);
    item_data_entry_t **link = find_entry(item, slot);
    if (!size) {
        if (*link) remove_entry(link);
        mtx_unlock(&entries_lock);
        return true;
    }

    /* 先复制再替换，调用方可以传入当前条目里的数据。 */
    item_data_entry_t *entry = malloc(sizeof(*entry) + size);
    if (!entry) { mtx_unlock(&entries_lock); return false; }
    entry->weak_item = il2cpp_gchandle_new_weakref(item, false);
    if (!entry->weak_item) {
        free(entry);
        mtx_unlock(&entries_lock);
        return false;
    }
    entry->size = size;
    entry->slot = slot;
    entry->type = type;
    memcpy(entry->bytes, data, size);
    if (*link) remove_entry(link);
    entry->next = *link;
    *link = entry;
    mtx_unlock(&entries_lock);
    return true;
}

size_t tef_item_instance_data_get(patch_handle_t item, void *data, size_t capacity) {
    return read_entry(item, -1, 0, data, capacity);
}

bool tef_item_instance_data_set(patch_handle_t item, const void *data, size_t size) {
    return write_entry(item, -1, 0, data, size);
}

size_t tef_chest_slot_data_get(patch_handle_t chest, int slot, int type, void *data, size_t capacity) {
    return slot >= 0 && type > 0 ? read_entry(chest, slot, type, data, capacity) : 0;
}

bool tef_chest_slot_data_set(patch_handle_t chest, int slot, int type, const void *data, size_t size) {
    return slot >= 0 && (type > 0 || !size) && write_entry(chest, slot, type, data, size);
}

static bool copy_entry(patch_handle_t src, int src_slot, int src_type,
                       patch_handle_t dst, int dst_slot, int dst_type, bool clear_empty) {
    size_t size;
    unsigned char *data = tef_instance_snapshot(src, src_slot, src_type, 0, &size);
    if (size && !data) return false;
    const bool ok = (size || clear_empty) && write_entry(dst, dst_slot, dst_type, data, size);
    free(data);
    return ok;
}

void tef_item_instance_data_clear_all(void) {
    call_once(&init_lock_once, init_lock);
    if (!entries_lock_ready) return;
    mtx_lock(&entries_lock);
    while (entries) remove_entry(&entries);
    mtx_unlock(&entries_lock);
}

static void copy_postfix(patch_handle_t item, void **args, void *result,
                         const patch_method_signature_t *signature) {
    (void)args;
    (void)signature;
    if (!result || !hooks_ready) return;
    const patch_handle_t copy = *(const patch_handle_t *)result;
    if (copy && copy != item) tef_item_instance_data_copy(copy, item);
}

static void reset_postfix(patch_handle_t item, void **args, void *result,
                          const patch_method_signature_t *signature) {
    (void)args;
    (void)result;
    (void)signature;
    if (hooks_ready) tef_item_instance_data_set(item, NULL, 0);
}

static void sync_storage(patch_handle_t storage, int slot, bool to_chest) {
    patch_handle_t chest = PATCH_NULL, items = PATCH_NULL;
    patchlib_field_get_value(storage_chest, storage, &chest);
    if (!chest) return;
    patchlib_field_get_value(storage_items, storage, &items);
    if (!items) { patchlib_free(chest); return; }
    int capacity = 0;
    patchlib_field_get_value(chest_capacity, chest, &capacity);
    if (capacity > (int)patchlib_array_length(items)) capacity = (int)patchlib_array_length(items);
    const int start = slot < 0 ? 0 : slot;
    const int end = slot < 0 ? capacity : slot < capacity ? slot + 1 : slot;
    for (int i = start; i < end; ++i) {
        patch_handle_t item = PATCH_NULL;
        if (!patchlib_array_at(items, (size_t)i, &item) || !item) {
            if (to_chest) tef_chest_slot_data_set(chest, i, 0, NULL, 0);
            continue;
        }
        int type = 0;
        patchlib_field_get_value(field_type, item, &type);
        if (to_chest) {
            copy_entry(item, -1, 0, chest, i, type, true);
        } else {
            copy_entry(chest, i, type, item, -1, 0, false);
        }
        patchlib_free(item);
    }
    patchlib_free(items);
    patchlib_free(chest);
}

static int sync_slot(void **args, const patch_method_signature_t *signature) {
    return signature && tefstd_vector_size(&signature->arg_types) == 1
        ? (args && args[0] && *(const int *)args[0] >= 0 ? *(const int *)args[0] : INT_MAX) : -1;
}

static void sync_to_chest(patch_handle_t storage, void **args, void *result,
                          const patch_method_signature_t *signature) {
    (void)result;
    if (hooks_ready) sync_storage(storage, sync_slot(args, signature), true);
}

static void sync_from_chest(patch_handle_t storage, void **args, void *result,
                            const patch_method_signature_t *signature) {
    (void)result;
    if (hooks_ready) sync_storage(storage, sync_slot(args, signature), false);
}

static chest_sort_scope_t sort_scope(void) {
    const size_t capacity = sizeof(sort_scopes) / sizeof(sort_scopes[0]);
    return sort_depth && sort_depth <= capacity ? sort_scopes[sort_depth - 1] : (chest_sort_scope_t){0};
}

static void push_chest_scope(patch_handle_t chest) {
    ++sort_depth;
    if (sort_depth <= sizeof(sort_scopes) / sizeof(sort_scopes[0])) {
        chest_sort_scope_t *scope = &sort_scopes[sort_depth - 1];
        scope->chest = chest;
        scope->array = PATCH_NULL;
        if (scope->chest) patchlib_field_get_value(chest_items, scope->chest, &scope->array);
    }
}

static bool sort_chest_begin(patch_handle_t instance, void **args,
                            const patch_method_signature_t *signature, void *result) {
    (void)instance; (void)signature; (void)result;
    push_chest_scope(args && args[0] ? *(patch_handle_t *)args[0] : PATCH_NULL);
    return false;
}

static bool quickstack_begin(patch_handle_t instance, void **args,
                            const patch_method_signature_t *signature, void *result) {
    (void)instance; (void)signature; (void)result;
    patch_handle_t destination = args && args[1] ? *(patch_handle_t *)args[1] : PATCH_NULL;
    patch_handle_t chest = PATCH_NULL;
    if (destination) {
        const unsigned char *inventory = patchlib_field_get_pointer(quickstack_inventory, destination);
        if (inventory) memcpy(&chest, inventory + quickstack_chest_offset, sizeof(chest));
    }
    push_chest_scope(chest);
    return false;
}

static void quickstack_end(patch_handle_t instance, void **args, void *result,
                          const patch_method_signature_t *signature) {
    (void)instance; (void)args; (void)result; (void)signature;
    if (sort_depth) --sort_depth;
}

static void sort_chest_end(patch_handle_t instance, void **args, void *result,
                           const patch_method_signature_t *signature) {
    (void)instance; (void)args; (void)result; (void)signature;
    const chest_sort_scope_t scope = sort_scope();
    if (sort_depth) --sort_depth;
    if (!scope.array || patchlib_array_element_size(scope.array) != 6) return;
    for (size_t i = 0, count = patchlib_array_length(scope.array); i < count; ++i) {
        int16_t item[3];
        if (patchlib_array_at(scope.array, i, item) && (item[0] <= 0 || item[1] <= 0))
            tef_chest_slot_data_set(scope.chest, (int)i, 0, NULL, 0);
    }
}

static void sort_expand(patch_handle_t slot, void **args, void *result,
                        const patch_method_signature_t *signature) {
    (void)args; (void)signature;
    const chest_sort_scope_t scope = sort_scope();
    size_t index;
    if (!result || !scope.array || !patchlib_android_array_index_at_address(scope.array, slot, &index)) return;
    const patch_handle_t item = *(patch_handle_t *)result;
    if (!item) return;
    int type = 0;
    patchlib_field_get_value(field_type, item, &type);
    copy_entry(scope.chest, (int)index, type, item, -1, 0, false);
}

static void sort_store(patch_handle_t slot, void **args, void *result,
                       const patch_method_signature_t *signature) {
    (void)result; (void)signature;
    const chest_sort_scope_t scope = sort_scope();
    size_t index;
    if (!args || !args[0] || !scope.array
        || !patchlib_android_array_index_at_address(scope.array, slot, &index)) return;
    patch_handle_t item = *(patch_handle_t *)args[0];
    int type = 0;
    if (item) patchlib_field_get_value(field_type, item, &type);
    copy_entry(item, -1, 0, scope.chest, (int)index, type, true);
}

static bool install_quickstack(void) {
    patch_handle_t quickstack = patchlib_type_get_type("Terraria.GameContent", "QuickStacking");
    patch_handle_t helper = quickstack ? patchlib_type_get_inner_type(quickstack, "DestinationHelper") : PATCH_NULL;
    patch_handle_t inventory = patchlib_type_get_type("Terraria.GameContent", "DestinationInventory");
    patch_handle_t field_chest = inventory ? patchlib_type_get_field(inventory, "chest") : PATCH_NULL;
    quickstack_inventory = helper ? patchlib_type_get_field(helper, "Inventory") : PATCH_NULL;
    patch_handle_t insert = quickstack
        ? patchlib_type_get_method_by_param_count(quickstack, "InsertIntoFreeSlot", 3) : PATCH_NULL;
    bool installed = false;
    if (field_chest && quickstack_inventory && insert && il2cpp_field_get_offset) {
        const size_t boxed_offset = il2cpp_field_get_offset(field_chest);
        const size_t header_size = 2 * sizeof(void *);
        const size_t size = patchlib_field_get_size(quickstack_inventory);
        if (boxed_offset >= header_size && size >= sizeof(patch_handle_t)
            && boxed_offset - header_size <= size - sizeof(patch_handle_t)) {
            quickstack_chest_offset = boxed_offset - header_size;
            installed = patchlib_install_prepost_hook(insert, quickstack_begin, quickstack_end) != PATCH_HOOK_INVALID_ID;
        }
    }
    patchlib_free(insert);
    patchlib_free(field_chest);
    patchlib_free(inventory);
    patchlib_free(helper);
    patchlib_free(quickstack);
    return installed;
}

static void install_chest_transfers(patch_handle_t chest) {
    patch_handle_t sorting = patchlib_type_get_type("Terraria.UI", "ItemSorting");
    patch_handle_t cell = patchlib_type_get_type("Terraria", "ChestItem");
    patch_handle_t boolean = patchlib_type_get_type("System", "Boolean");
    if (chest && sorting && cell && boolean && chest_items) {
        const patch_handle_t parameters[] = {chest, boolean, boolean};
        patch_handle_t sort = patchlib_type_get_method_by_param_types(sorting, "SortInventory", 3, parameters);
        patch_handle_t expand = patchlib_type_get_method_by_param_count(cell, "ExpandItem", 0);
        patch_handle_t store = patchlib_type_get_method_by_param_count(cell, "SetToItem", 1);
        if (expand && store) {
            const patch_hook_id_t a = patchlib_install_prepost_hook(expand, NULL, sort_expand);
            const patch_hook_id_t b = patchlib_install_prepost_hook(store, NULL, sort_store);
            bool sorting_installed = false, quickstack_installed = false;
            if (a != PATCH_HOOK_INVALID_ID && b != PATCH_HOOK_INVALID_ID) {
                sorting_installed = sort && patchlib_install_prepost_hook(sort, sort_chest_begin, sort_chest_end)
                    != PATCH_HOOK_INVALID_ID;
                quickstack_installed = install_quickstack();
            }
            if (!sorting_installed && !quickstack_installed) {
                if (a != PATCH_HOOK_INVALID_ID) patchlib_uninstall_hook(a);
                if (b != PATCH_HOOK_INVALID_ID) patchlib_uninstall_hook(b);
            }
        }
        patchlib_free(sort);
        patchlib_free(expand);
        patchlib_free(store);
    }
    patchlib_free(sorting);
    patchlib_free(cell);
    patchlib_free(boolean);
}

void tef_item_instance_data_install(patch_handle_t item_class, patch_handle_t set_defaults) {
    if (!item_class || !set_defaults || !il2cpp_gchandle_new_weakref
        || !il2cpp_gchandle_get_target || !il2cpp_gchandle_free) return;
    field_type = patchlib_type_get_field(item_class, "type");
    field_stack = patchlib_type_get_field(item_class, "stack");
    if (!field_type) return;
    const char *names[] = {"Clone", "DeepClone"};
    patch_hook_id_t hooks[] = {PATCH_HOOK_INVALID_ID, PATCH_HOOK_INVALID_ID, PATCH_HOOK_INVALID_ID};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        patch_handle_t method = patchlib_type_get_method_by_param_count(item_class, names[i], 0);
        if (method) hooks[i] = patchlib_install_prepost_hook(method, NULL, copy_postfix);
        patchlib_free(method);
    }
    hooks[2] = patchlib_install_prepost_hook(set_defaults, NULL, reset_postfix);
    hooks_ready = hooks[0] != PATCH_HOOK_INVALID_ID && hooks[1] != PATCH_HOOK_INVALID_ID
        && hooks[2] != PATCH_HOOK_INVALID_ID;
    if (!hooks_ready) {
        for (size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i)
            if (hooks[i] != PATCH_HOOK_INVALID_ID) patchlib_uninstall_hook(hooks[i]);
        return;
    }

    patch_handle_t storage = patchlib_type_get_type("Terraria", "InventoryStorage");
    patch_handle_t chest = patchlib_type_get_type("Terraria", "Chest");
    storage_chest = storage ? patchlib_type_get_field(storage, "underlyingChest") : PATCH_NULL;
    storage_items = storage ? patchlib_type_get_field(storage, "item") : PATCH_NULL;
    chest_capacity = chest ? patchlib_type_get_field(chest, "maxItems") : PATCH_NULL;
    chest_items = chest ? patchlib_type_get_field(chest, "item") : PATCH_NULL;
    if (storage_chest && storage_items && chest_capacity) {
        const char *methods[] = {"SyncToChest", "SyncToChestItem", "SyncFromChest", "SyncFromChestItem"};
        for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); ++i) {
            patch_handle_t method = patchlib_type_get_method_by_param_count(storage, methods[i], (int)(i % 2));
            if (method) patchlib_install_prepost_hook(method, NULL, i < 2 ? sync_to_chest : sync_from_chest);
            patchlib_free(method);
        }
    }
    install_chest_transfers(chest);
    tef_item_drop_data_install(item_class);
    patchlib_free(storage);
    patchlib_free(chest);
}

static bool is_custom_item(patch_handle_t item) {
    if (!hooks_ready || !item) return false;
    int type = 0;
    patchlib_field_get_value(field_type, item, &type);
    const int base = terraria_item_id_get_count();
    return base > 0 && type >= base && terraria_item_manager_get_item(type);
}

bool terraria_item_instance_data_available(void) { return hooks_ready; }

size_t terraria_item_instance_data_read(patch_handle_t item, void *data, size_t capacity) {
    return is_custom_item(item) ? tef_item_instance_data_get(item, data, capacity) : 0;
}

bool terraria_item_instance_data_write(patch_handle_t item, const void *data, size_t size) {
    return is_custom_item(item) && tef_item_instance_data_set(item, data, size);
}

static bool is_single_vanilla_item(patch_handle_t item) {
    if (!hooks_ready || !patchlib_is_valid(field_stack) || !patchlib_is_valid(item)) return false;
    int type = 0, stack = 0;
    patchlib_field_get_value(field_type, item, &type);
    patchlib_field_get_value(field_stack, item, &stack);
    return type > 0 && type < terraria_item_id_get_count() && stack == 1;
}

size_t terraria_vanilla_item_instance_data_read(patch_handle_t item, void *data, size_t capacity) {
    return is_single_vanilla_item(item) ? tef_item_instance_data_get(item, data, capacity) : 0;
}

bool terraria_vanilla_item_instance_data_write(patch_handle_t item, const void *data, size_t size) {
    return is_single_vanilla_item(item) && tef_item_instance_data_set(item, data, size);
}

static bool read_chest_slot(patch_handle_t chest, int slot, int16_t cell[3]) {
    if (!hooks_ready || !chest_items || !chest || slot < 0) return false;
    patch_handle_t array = PATCH_NULL;
    patchlib_field_get_value(chest_items, chest, &array);
    return array && patchlib_array_element_size(array) == 6 && (size_t)slot < patchlib_array_length(array)
        && patchlib_array_at(array, (size_t)slot, cell) && cell[0] > 0 && cell[1] > 0;
}

size_t terraria_chest_slot_read_instance_data(patch_handle_t chest, int slot, void *data, size_t capacity) {
    int16_t cell[3];
    if (!read_chest_slot(chest, slot, cell)) return 0;
    if (cell[0] < terraria_item_id_get_count() ? cell[1] != 1 : !terraria_item_manager_get_item(cell[0])) return 0;
    return tef_chest_slot_data_get(chest, slot, cell[0], data, capacity);
}

bool terraria_chest_slot_write_instance_data(patch_handle_t chest, int slot, const void *data, size_t size) {
    int16_t cell[3];
    if (!read_chest_slot(chest, slot, cell)) return false;
    if (cell[0] < terraria_item_id_get_count() ? cell[1] != 1 : !terraria_item_manager_get_item(cell[0])) return false;
    return tef_chest_slot_data_set(chest, slot, cell[0], data, size);
}

bool terraria_chest_slot_copy_instance_data(patch_handle_t source, patch_handle_t destination, int slot) {
    int16_t original[3], copied[3];
    if (source == destination || !read_chest_slot(source, slot, original)
        || !read_chest_slot(destination, slot, copied) || memcmp(original, copied, sizeof(original)) != 0) return false;
    return copy_entry(source, slot, original[0], destination, slot, original[0], true);
}
#else
size_t terraria_vanilla_item_instance_data_read(patch_handle_t item, void *data, size_t capacity) {
    (void)item; (void)data; (void)capacity;
    return 0;
}
bool terraria_vanilla_item_instance_data_write(patch_handle_t item, const void *data, size_t size) {
    (void)item; (void)data; (void)size;
    return false;
}
size_t terraria_chest_slot_read_instance_data(patch_handle_t chest, int slot, void *data, size_t capacity) {
    (void)chest; (void)slot; (void)data; (void)capacity;
    return 0;
}
bool terraria_chest_slot_write_instance_data(patch_handle_t chest, int slot, const void *data, size_t size) {
    (void)chest; (void)slot; (void)data; (void)size;
    return false;
}
bool terraria_chest_slot_copy_instance_data(patch_handle_t source, patch_handle_t destination, int slot) {
    (void)source; (void)destination; (void)slot;
    return false;
}
size_t tef_chest_slot_data_get(patch_handle_t chest, int slot, int type, void *data, size_t capacity) {
    (void)chest; (void)slot; (void)type; (void)data; (void)capacity;
    return 0;
}
bool tef_chest_slot_data_set(patch_handle_t chest, int slot, int type, const void *data, size_t size) {
    (void)chest; (void)slot; (void)type; (void)data; (void)size;
    return false;
}
size_t tef_item_instance_data_get(patch_handle_t item, void *data, size_t capacity) {
    (void)item;
    (void)data;
    (void)capacity;
    return 0;
}

bool tef_item_instance_data_set(patch_handle_t item, const void *data, size_t size) {
    (void)item;
    (void)data;
    (void)size;
    return false;
}

unsigned char *tef_instance_snapshot(patch_handle_t object, int slot, int type, size_t prefix, size_t *size) {
    (void)object; (void)slot; (void)type; (void)prefix;
    *size = 0;
    return NULL;
}
void tef_item_instance_data_clear_all(void) {}
void tef_item_instance_data_install(patch_handle_t cls, patch_handle_t defaults) { (void)cls; (void)defaults; }
bool terraria_item_instance_data_available(void) { return false; }
size_t terraria_item_instance_data_read(patch_handle_t item, void *data, size_t capacity) {
    return tef_item_instance_data_get(item, data, capacity);
}
bool terraria_item_instance_data_write(patch_handle_t item, const void *data, size_t size) {
    return tef_item_instance_data_set(item, data, size);
}
#endif

bool tef_item_instance_data_copy(patch_handle_t destination, patch_handle_t source) {
#if defined(__ANDROID__)
    return copy_entry(source, -1, 0, destination, -1, 0, true);
#else
    (void)source; (void)destination;
    return false;
#endif
}

size_t terraria_item_instance_data_limit(void) { return TEF_ITEM_INSTANCE_DATA_MAX; }
