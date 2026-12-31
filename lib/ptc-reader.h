/**
 * ptc-reader.h - random access reader for partclone images
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * #PtcReader opens a format 0001/0002 image, parses its header and bitmap and
 * allows block or byte range reads without restoring the image to a device.
 * Blocks absent from
 * the image bitmap are returned as zeros.  The used-block bitmap is exposed
 * through an opaque #PtcBitmap borrowed from the reader.
 *
 * The reader is independent of the clone engine globals and uses pread(2) on
 * the image file, so separate readers can be used concurrently.  It is
 * read-only and never modifies the image.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_READER_H
#define PTC_READER_H

#include <stddef.h>
#include <stdint.h>

#include "ptc-bitmap.h"
#include "ptc-image.h"
#include "ptc-types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PtcReader PtcReader;

/**
 * ptc_reader_new:
 * @image_path: path to a format 0001 or 0002 partclone image.
 * @error: (nullable): return location for an error report.
 *
 * Opens @image_path, validates its header and bitmap CRC and prepares it for
 * reading.  Data block checksums are not verified by this reader; use
 * PtcClient in %PTC_MODE_CHKIMG to validate all data checksums.
 *
 * Returns: (transfer full) (nullable): a new #PtcReader, or %NULL on error.
 */
PtcReader *ptc_reader_new(const char *image_path, PtcError *error);

/**
 * ptc_reader_new_from_image:
 * @image: a #PtcImage previously opened with ptc_image_new_from_file().
 * @error: (nullable): return location for an error report.
 *
 * Convenience variant of ptc_reader_new() that uses the path and metadata of
 * an open #PtcImage.
 *
 * Returns: (transfer full) (nullable): a new #PtcReader, or %NULL on error.
 */
PtcReader *ptc_reader_new_from_image(const PtcImage *image, PtcError *error);

/**
 * ptc_reader_free:
 * @self: (nullable): a #PtcReader.
 *
 * Releases the reader and its bitmap.
 */
void ptc_reader_free(PtcReader *self);

/**
 * ptc_reader_get_bitmap:
 * @self: a #PtcReader.
 *
 * Returns: (transfer none) (nullable): the used-block bitmap of the image,
 *   borrowed from @self and valid until ptc_reader_free().
 */
const PtcBitmap *ptc_reader_get_bitmap(const PtcReader *self);

/// Returns: the block size in bytes, or 0 when @self is %NULL.
uint32_t ptc_reader_get_block_size(const PtcReader *self);

/// Returns: the number of logical blocks in the image.
uint64_t ptc_reader_get_total_blocks(const PtcReader *self);

/// Returns: the number of blocks present in the image bitmap.
uint64_t ptc_reader_get_used_blocks(const PtcReader *self);

/// Returns: the logical device size in bytes.
uint64_t ptc_reader_get_device_size(const PtcReader *self);

/// Returns: (nullable): the filesystem magic string recorded in the image.
const char *ptc_reader_get_filesystem(const PtcReader *self);

/**
 * ptc_reader_read_blocks:
 * @self: a #PtcReader.
 * @block_index: first 0-based block to read.
 * @block_count: number of blocks to read.
 * @buffer: destination buffer of at least @block_count * block size bytes.
 * @error: (nullable): return location for an error report.
 *
 * Reads @block_count logical blocks starting at @block_index.  Blocks marked
 * absent in the image bitmap are filled with zeros.
 *
 * Returns: %PTC_OK, or a negative @PtcStatus value on error.
 */
PtcStatus ptc_reader_read_blocks(PtcReader *self, uint64_t block_index,
                                 uint64_t block_count, void *buffer,
                                 PtcError *error);

/**
 * ptc_reader_read:
 * @self: a #PtcReader.
 * @offset: byte offset in the logical device.
 * @buffer: destination buffer.
 * @length: number of bytes to read.
 * @bytes_read: (out) (optional): number of bytes actually read.
 * @error: (nullable): return location for an error report.
 *
 * Reads up to @length bytes starting at byte @offset.  The read is clamped to
 * ptc_reader_get_device_size(); absent blocks are returned as zeros.
 *
 * Returns: %PTC_OK, or a negative @PtcStatus value on error.
 */
PtcStatus ptc_reader_read(PtcReader *self, uint64_t offset, void *buffer,
                          size_t length, size_t *bytes_read, PtcError *error);

#ifdef __cplusplus
}
#endif

#endif /* PTC_READER_H */
