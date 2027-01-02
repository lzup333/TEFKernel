#ifndef TEFKERNEL_CHEST_INSTANCE_NET_H
#define TEFKERNEL_CHEST_INSTANCE_NET_H

#include <stdbool.h>
#include <stddef.h>

bool tef_chest_instance_net_receive(const char *owner, const char *channel, const void *data, size_t size, int sender);
void tef_chest_instance_net_after_send(int chest, float slot, int recipient);
void tef_chest_instance_net_note_update(int sender, const void *packet, size_t size);

#endif
