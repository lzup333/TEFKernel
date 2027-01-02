#ifndef TEFKERNEL_DESKTOP_MANAGED_PATCHES_H
#define TEFKERNEL_DESKTOP_MANAGED_PATCHES_H

#include "patchlib/type.h"

/* 返回由调用方释放的托管类型句柄。 */
patch_handle_t tef_desktop_patch_type(const char *name);

#endif
