/**
 * ptc-image.h - part of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * A read-only, introspectable view of a partclone image.
 *
 * PtcImage reads the metadata of a format 0001 or 0002 image without touching
 * its data.
 *
 * The API is plain C: all types are opaque handles, enums, or the simple
 * PtcError structure from ptc-types.h.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_IMAGE_H
#define PTC_IMAGE_H

#include <stdint.h>

#include "ptc-types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PtcImage PtcImage;

/**
 * ptc_image_new_from_file:
 * @path: path to a partclone image.
 * @error: (nullable): return location for an error report.
 *
 * Reads the metadata of the image at @path.
 *
 * Like ptc_client_run(), this uses the engine's process-wide state and fails
 * immediately with %PTC_ERR_BUSY if another operation is already running in
 * the process.  Unlike the clone engine it never exits or aborts: malformed
 * or truncated images are reported through @error.
 *
 * Returns: (transfer full) (nullable): a new #PtcImage, or %NULL on error.
 * Release it with ptc_image_free().
 */
PtcImage *ptc_image_new_from_file(const char *path, PtcError *error);

/**
 * ptc_image_free:
 * @image: (nullable): a #PtcImage.
 *
 * Releases an image.
 */
void ptc_image_free(PtcImage *image);

/// Returns: the image version, "0001" or "0002".
const char   *ptc_image_get_version(const PtcImage *self);

/// Returns: the source device size in bytes.
uint64_t      ptc_image_get_disk_size(const PtcImage *self);

/// Returns: the logical sector size in bytes.
uint32_t      ptc_image_get_sector_size(const PtcImage *self);

/// Returns: (nullable): the filesystem magic recorded in the image.
const char   *ptc_image_get_filesystem(const PtcImage *self);

/// Returns: (nullable): the path used to open the image.
const char   *ptc_image_get_path(const PtcImage *self);

#ifdef __cplusplus
}
#endif

#endif /* PTC_IMAGE_H */
