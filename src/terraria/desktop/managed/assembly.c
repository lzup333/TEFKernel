#include "internal/terraria/desktop/managed_patches.h"

#include "desktop_patches_assembly.h"
#include "patchlib/method.h"
#include "patchlib/scope.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/string.h"

/* 桌面内核与游戏运行时同生命周期。保留程序集句柄供补丁模块共用。 */
static patch_handle_t desktop_patches;

static void load_desktop_patches(patch_handle_t assembly_type) {
    patch_scope {
        patch_own(byte_type, patchlib_type_get_type("System", "Byte"));
        const char *params[] = { "rawAssembly" };
        patch_own(load, patchlib_type_get_method_by_param_names(assembly_type, "Load", 1, params));
        if (!byte_type || !load) break;

        patch_own(bytes, patchlib_array_create(sizeof(desktop_patches_assembly), byte_type));
        if (!bytes || !patchlib_array_copy_from_c(bytes, desktop_patches_assembly,
                                                  sizeof(desktop_patches_assembly))) break;

        patch_handle_t assembly = PATCH_NULL;
        void *args[] = { &bytes };
        if (patchlib_method_invoke_args(load, PATCH_NULL, &assembly, args))
            desktop_patches = assembly;
        else
            patchlib_free(assembly);
    }
}

patch_handle_t tef_desktop_patch_type(const char *name) {
    patch_handle_t type = PATCH_NULL;
    patch_scope {
        patch_own(assembly_type, patchlib_type_get_type("System.Reflection", "Assembly"));
        if (!assembly_type) break;
        if (!desktop_patches) load_desktop_patches(assembly_type);
        if (!desktop_patches) break;

        patch_own(get_type, patchlib_type_get_method_by_param_count(assembly_type, "GetType", 1));
        patch_own(type_name, patchlib_string_create(name));
        if (!get_type || !type_name) break;

        void *args[] = { &type_name };
        if (!patchlib_method_invoke_args(get_type, desktop_patches, &type, args)) {
            patchlib_free(type);
            type = PATCH_NULL;
        }
    }
    return type;
}
