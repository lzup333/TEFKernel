#ifndef TEFKERNEL_ITEM_DROP_NET_H
#define TEFKERNEL_ITEM_DROP_NET_H

#include <stdbool.h>
#include <stddef.h>
#include "patchlib/type.h"

bool tef_item_drop_net_receive(const char *owner, const char *channel, const void *data, size_t size, int sender);
void tef_item_drop_net_before_vanilla(int sender, const void *packet, size_t size);
void tef_item_drop_net_after_vanilla(const void *packet, size_t size);
void tef_item_drop_net_send(int index, int recipient, int ignore);
void tef_item_drop_net_attach_spawn(int index, int type, int stack, patch_handle_t item);

void tef_item_drop_data_install(patch_handle_t item_class);

#endif
