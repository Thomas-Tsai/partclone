/**
 * ptc-plugin-fixture.c - fake backend module used by ptc-plugin-test
 *
 * Compiled several times with different PLUGIN_* defines to verify that the
 * core rejects plugins with an incompatible ABI version, a short descriptor
 * or missing callbacks while still loading a well-formed plugin.
 */

#include "ptc-fs-backend.h"

#ifndef PLUGIN_NAME
# define PLUGIN_NAME "fixture_valid"
#endif

#ifdef PLUGIN_BAD_SIZE
# define FIXTURE_SIZE 4u
#else
# define FIXTURE_SIZE ((uint32_t)sizeof(ptc_fs_backend))
#endif

#ifdef PLUGIN_BAD_ABI
# define FIXTURE_ABI (PTC_FS_BACKEND_ABI_VERSION + 1u)
#else
# define FIXTURE_ABI PTC_FS_BACKEND_ABI_VERSION
#endif

static void
fixture_read_super(char *device, file_system_info *fs_info)
{
    (void)device;
    (void)fs_info;
}

#ifndef PLUGIN_MISSING_CALLBACK
static void
fixture_read_bitmap(char *device, file_system_info fs_info,
                    unsigned long *bitmap, int pui)
{
    (void)device;
    (void)fs_info;
    (void)bitmap;
    (void)pui;
}
#endif

const ptc_fs_backend ptc_fs_backend_module = {
    .struct_size = FIXTURE_SIZE,
    .abi_version = FIXTURE_ABI,
    .name = PLUGIN_NAME,
    .magic = "fixture_MAGIC",
    .description = "plugin ABI test fixture",
    .read_super_blocks = fixture_read_super,
#ifdef PLUGIN_MISSING_CALLBACK
    .read_bitmap = NULL,
#else
    .read_bitmap = fixture_read_bitmap,
#endif
    .post_clone_fixup = NULL,
};
