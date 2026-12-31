/**
 * ptc-bitmap.c - opaque used-block bitmap implementation
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ptc-bitmap.h"
#include "ptc-bitmap-internal.h"

static void
bitmap_set_error(PtcError *error, int code, const char *fmt, ...)
{
    va_list ap;

    if (error == NULL)
        return;
    error->code = code;
    va_start(ap, fmt);
    vsnprintf(error->message, sizeof(error->message), fmt, ap);
    va_end(ap);
}

static int
bitmap_words_for_blocks(uint64_t block_count, size_t *word_count)
{
    uint64_t words;

    if (block_count > UINT64_MAX - (PTC_BITS_PER_WORD - 1))
        return -1;
    words = (block_count + (PTC_BITS_PER_WORD - 1)) / PTC_BITS_PER_WORD;
    if (words > (uint64_t)SIZE_MAX / sizeof(unsigned long))
        return -1;
    *word_count = (size_t)words;
    return 0;
}

PtcBitmap *
ptc_bitmap_new(uint64_t total_blocks, int initially_set, PtcError *error)
{
    PtcBitmap *self;
    size_t word_count = 0;

    ptc_error_clear(error);
    if (bitmap_words_for_blocks(total_blocks, &word_count) != 0) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG,
                         "bitmap block count is too large");
        return NULL;
    }

    self = calloc(1, sizeof(*self));
    if (self == NULL) {
        bitmap_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return NULL;
    }
    self->block_count = total_blocks;
    self->word_count = word_count;
    if (word_count > 0) {
        self->words = calloc(word_count, sizeof(*self->words));
        if (self->words == NULL) {
            free(self);
            bitmap_set_error(error, PTC_ERR_NOMEM, "not enough memory");
            return NULL;
        }
        if (initially_set) {
            memset(self->words, 0xFF, word_count * sizeof(*self->words));
            ptc_bitmap_normalize(self);
            self->used_count = total_blocks;
        }
    }
    return self;
}

void
ptc_bitmap_free(PtcBitmap *self)
{
    if (self == NULL)
        return;
    free(self->words);
    free(self);
}

uint64_t
ptc_bitmap_get_block_count(const PtcBitmap *self)
{
    return self != NULL ? self->block_count : 0;
}

uint64_t
ptc_bitmap_get_used_count(const PtcBitmap *self)
{
    return self != NULL ? self->used_count : 0;
}

void
ptc_bitmap_normalize(PtcBitmap *self)
{
    size_t i;
    uint64_t used = 0;

    if (self == NULL)
        return;
    if (self->word_count > 0 && self->block_count % PTC_BITS_PER_WORD != 0) {
        unsigned int valid = (unsigned int)(self->block_count % PTC_BITS_PER_WORD);
        unsigned long mask = valid == PTC_BITS_PER_WORD
                                 ? ~0UL
                                 : ((1UL << valid) - 1UL);
        self->words[self->word_count - 1] &= mask;
    }
    for (i = 0; i < self->word_count; i++)
        used += (uint64_t)PTC_POPCOUNTL(self->words[i]);
    self->used_count = used;
}

static int
bitmap_valid_block(const PtcBitmap *self, uint64_t block, PtcError *error)
{
    if (self == NULL) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG, "bitmap is NULL");
        return 0;
    }
    if (block >= self->block_count) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG,
                         "block %llu is out of range (%llu blocks)",
                         (unsigned long long)block,
                         (unsigned long long)self->block_count);
        return 0;
    }
    return 1;
}

int
ptc_bitmap_test(const PtcBitmap *self, uint64_t block, PtcError *error)
{
    size_t word;
    unsigned int bit;

    ptc_error_clear(error);
    if (!bitmap_valid_block(self, block, error))
        return PTC_ERR_INVALID_ARG;
    word = (size_t)(block / PTC_BITS_PER_WORD);
    bit = (unsigned int)(block % PTC_BITS_PER_WORD);
    return (int)((self->words[word] >> bit) & 1UL);
}

PtcStatus
ptc_bitmap_set(PtcBitmap *self, uint64_t block, PtcError *error)
{
    size_t word;
    unsigned int bit;
    unsigned long mask;

    ptc_error_clear(error);
    if (!bitmap_valid_block(self, block, error))
        return PTC_ERR_INVALID_ARG;
    word = (size_t)(block / PTC_BITS_PER_WORD);
    bit = (unsigned int)(block % PTC_BITS_PER_WORD);
    mask = 1UL << bit;
    if ((self->words[word] & mask) == 0) {
        self->words[word] |= mask;
        self->used_count++;
    }
    return PTC_OK;
}

PtcStatus
ptc_bitmap_clear(PtcBitmap *self, uint64_t block, PtcError *error)
{
    size_t word;
    unsigned int bit;
    unsigned long mask;

    ptc_error_clear(error);
    if (!bitmap_valid_block(self, block, error))
        return PTC_ERR_INVALID_ARG;
    word = (size_t)(block / PTC_BITS_PER_WORD);
    bit = (unsigned int)(block % PTC_BITS_PER_WORD);
    mask = 1UL << bit;
    if ((self->words[word] & mask) != 0) {
        self->words[word] &= ~mask;
        self->used_count--;
    }
    return PTC_OK;
}

PtcStatus
ptc_bitmap_export_packed(const PtcBitmap *self, uint8_t *buffer,
                         size_t buffer_size, PtcError *error)
{
    uint64_t bytes, i;

    ptc_error_clear(error);
    if (self == NULL || (buffer == NULL && self->block_count > 0)) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG, "invalid argument");
        return PTC_ERR_INVALID_ARG;
    }
    if (self->block_count > UINT64_MAX - 7) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG,
                         "bitmap block count is too large");
        return PTC_ERR_INVALID_ARG;
    }
    bytes = (self->block_count + 7) / 8;
    if (bytes > (uint64_t)buffer_size) {
        bitmap_set_error(error, PTC_ERR_INVALID_ARG,
                         "buffer is too small (%zu < %llu)",
                         buffer_size, (unsigned long long)bytes);
        return PTC_ERR_INVALID_ARG;
    }
    if (bytes > 0)
        memset(buffer, 0, (size_t)bytes);
    for (i = 0; i < self->block_count; i++) {
        if ((self->words[i / PTC_BITS_PER_WORD] >>
             (i % PTC_BITS_PER_WORD)) & 1UL)
            buffer[i / 8] |= (uint8_t)(1u << (i % 8));
    }
    return PTC_OK;
}
