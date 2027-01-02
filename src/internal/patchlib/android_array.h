#ifndef TEFKERNEL_ANDROID_ARRAY_H
#define TEFKERNEL_ANDROID_ARRAY_H

#include "patchlib/struct/array.h"

/* 地址必须是当前数组内某个元素的首字节。 */
bool patchlib_android_array_index_at_address(patch_handle_t array, const void *address, size_t *index);

#endif
