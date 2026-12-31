/**
 * libpartclone.h - public umbrella header of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * libpartclone turns the classic partclone tools into a shared library that
 * can be embedded in other applications.  The public API is pure C: it uses
 * only standard C types, plain callbacks, opaque handles and the PtcError
 * structure, with no GLib, GObject or GIO dependency.
 *
 * This header is self contained: it only pulls in the public PtcClient and
 * PtcImage APIs, never the internal clone-engine headers.  Link with
 * `pkg-config --cflags --libs partclone`.
 *
 * Typical use:
 *
 * |[<!-- language="C" -->
 * PtcClient *client = ptc_client_new ();
 * PtcError error;
 *
 * ptc_client_set_mode (client, PTC_MODE_CLONE);
 * ptc_client_set_source (client, "/dev/sda1");
 * ptc_client_set_target (client, "/backup/sda1.pcl");
 * ptc_client_set_backend (client, "extfs"); // or NULL to auto detect
 * if (ptc_client_run (client, NULL, NULL, NULL, &error) != PTC_OK)
 *     fprintf (stderr, "%s\n", error.message);
 * ptc_client_free (client);
 * ]|
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef LIBPARTCLONE_H
#define LIBPARTCLONE_H

#include "ptc-types.h"
#include "ptc-bitmap.h"
#include "ptc-client.h"
#include "ptc-image.h"
#include "ptc-reader.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * ptc_version_string:
 *
 * Returns: the libpartclone version, e.g. `"0.3.50"`.
 */
const char *ptc_version_string(void);

/**
 * ptc_backend_names:
 *
 * Lists every filesystem backend available to this installation of
 * libpartclone.  Backends are provided as loadable modules that are discovered
 * at runtime; the search path can be overridden with the PARTCLONE_PLUGIN_DIR
 * environment variable.
 *
 * Returns: (transfer none) (array zero-terminated=1): a %NULL terminated array
 * of backend names such as `"extfs"` or `"btrfs"`.  The array is owned by the
 * library and remains valid for the lifetime of the process.
 */
const char *const *ptc_backend_names(void);

/**
 * ptc_backend_available:
 * @name: a backend name or one of its historical aliases (e.g. `"ext4"`,
 *   `"vfat"`, `"hfsplus"`).
 *
 * Returns: non-zero if @name can be used with PtcClient.
 */
int ptc_backend_available(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* LIBPARTCLONE_H */
