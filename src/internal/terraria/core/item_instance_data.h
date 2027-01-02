#ifndef TEFKERNEL_ITEM_INSTANCE_DATA_H
#define TEFKERNEL_ITEM_INSTANCE_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include "terraria/wrapper/item_manager.h"

/* 获取一致快照，预留协议头空间。返回 NULL 且 size 非零表示分配失败。调用方 free。 */
unsigned char *tef_instance_snapshot(patch_handle_t object, int slot, int type, size_t prefix, size_t *size);

/* 把当前内容复制到调用方缓冲区，返回字节数；空内容或空间不足返回 0。 */
size_t tef_item_instance_data_get(patch_handle_t item, void *data, size_t capacity);
bool tef_item_instance_data_set(patch_handle_t item, const void *data, size_t size);
bool tef_item_instance_data_copy(patch_handle_t destination, patch_handle_t source);
void tef_item_instance_data_clear_all(void);
void tef_item_instance_data_install(patch_handle_t item_class, patch_handle_t set_defaults);
size_t tef_chest_slot_data_get(patch_handle_t chest, int slot, int type, void *data, size_t capacity);
bool tef_chest_slot_data_set(patch_handle_t chest, int slot, int type, const void *data, size_t size);

#endif
