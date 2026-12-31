/**
 * ptc-bitmap.h - opaque used-block bitmap of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * The bitmap API is plain C and hides the machine word layout of the
 * implementation.  A #PtcBitmap is an owned object created with
 * ptc_bitmap_new() or obtained (borrowed) from a #PtcReader.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_PUBLIC_BITMAP_H
#define PTC_PUBLIC_BITMAP_H

#include <stddef.h>
#include <stdint.h>

#include "ptc-types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PtcBitmap PtcBitmap;

/**
 * ptc_bitmap_new:
 * @total_blocks: number of bits (logical blocks) in the bitmap.
 * @initially_set: non-zero to start with every block marked used, zero to
 *   start with every block clear.
 * @error: (nullable): return location for an error report.
 *
 * Creates a bitmap with @total_blocks bits.
 *
 * Returns: (transfer full) (nullable): a new #PtcBitmap, or %NULL on error.
 * Free it with ptc_bitmap_free().
 */
PtcBitmap *ptc_bitmap_new(uint64_t total_blocks, int initially_set,
                          PtcError *error);

/**
 * ptc_bitmap_free:
 * @self: (nullable): a #PtcBitmap.
 *
 * Releases a bitmap.  A bitmap obtained from ptc_reader_get_bitmap() is owned
 * by the reader and must not be freed by the caller.
 */
void ptc_bitmap_free(PtcBitmap *self);

/// Returns: the number of bits in @self, or 0 when @self is %NULL.
uint64_t ptc_bitmap_get_block_count(const PtcBitmap *self);

/// Returns: the number of bits currently set in @self.
uint64_t ptc_bitmap_get_used_count(const PtcBitmap *self);

/**
 * ptc_bitmap_test:
 * @self: a #PtcBitmap.
 * @block: a 0-based block index.
 * @error: (nullable): return location for an error report.
 *
 * Returns: 1 when @block is set, 0 when it is clear, or a negative
 *   @PtcStatus value on error (for example %PTC_ERR_INVALID_ARG when @block
 *   is out of range).
 */
int ptc_bitmap_test(const PtcBitmap *self, uint64_t block, PtcError *error);

/**
 * ptc_bitmap_set:
 * @self: a #PtcBitmap.
 * @block: a 0-based block index.
 * @error: (nullable): return location for an error report.
 *
 * Marks @block as used.
 *
 * Returns: %PTC_OK, or a negative @PtcStatus value on error.
 */
PtcStatus ptc_bitmap_set(PtcBitmap *self, uint64_t block, PtcError *error);

/**
 * ptc_bitmap_clear:
 * @self: a #PtcBitmap.
 * @block: a 0-based block index.
 * @error: (nullable): return location for an error report.
 *
 * Marks @block as unused.
 *
 * Returns: %PTC_OK, or a negative @PtcStatus value on error.
 */
PtcStatus ptc_bitmap_clear(PtcBitmap *self, uint64_t block, PtcError *error);

/**
 * ptc_bitmap_export_packed:
 * @self: a #PtcBitmap.
 * @buffer: destination buffer.
 * @buffer_size: size of @buffer in bytes; it must be at least
 *   ceil(ptc_bitmap_get_block_count(self) / 8).
 * @error: (nullable): return location for an error report.
 *
 * Packs the bitmap into the byte layout used by format 0002 images: bit 0 of
 * byte 0 is block 0, bit 1 of byte 0 is block 1, and so on (LSB first).
 *
 * Returns: %PTC_OK, or a negative @PtcStatus value on error.
 */
PtcStatus ptc_bitmap_export_packed(const PtcBitmap *self, uint8_t *buffer,
                                   size_t buffer_size, PtcError *error);

#ifdef __cplusplus
}
#endif

#endif /* PTC_PUBLIC_BITMAP_H */
