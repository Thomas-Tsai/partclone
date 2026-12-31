/**
 * ptc-reader.c - random access reader for partclone images
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * This reader is deliberately self contained: it parses the format 0001/0002
 * headers and bitmaps directly with pread(2), without touching the clone
 * engine globals, log file or process-wide checksum state.  It validates the
 * header/bitmap CRCs and the declared data extent and then reconstructs
 * logical blocks on demand (absent blocks read as zeros).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ptc-reader.h"
#include "ptc-bitmap-internal.h"
#include "partclone.h"
#include "checksum.h"

struct PtcReader {
    int         fd;
    char       *path;
    char        filesystem[FS_MAGIC_SIZE + 1];
    uint32_t    block_size;
    uint32_t    blocks_per_cs;
    uint32_t    checksum_size;
    uint64_t    total_blocks;
    uint64_t    used_blocks;
    uint64_t    device_size;
    uint64_t    data_offset;
    uint64_t    file_size;
    int         has_file_size;
    PtcBitmap  *bitmap;
    uint64_t   *prefix;
    size_t      prefix_count;
};

static void
reader_set_error(PtcError *error, int code, const char *fmt, ...)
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
add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a > UINT64_MAX - b)
        return -1;
    *out = a + b;
    return 0;
}

static int
mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0 && b > UINT64_MAX / a)
        return -1;
    *out = a * b;
    return 0;
}

static uint32_t
checksum_size_for_mode(uint16_t mode)
{
    switch (mode) {
    case CSM_NONE:      return 0;
    case CSM_CRC32:     return 4;
    case CSM_CRC32_0001:return 4;
#ifdef HAVE_XXHASH
    case CSM_XXH64:     return 8;
    case CSM_XXH128:    return 16;
#endif
    default:            return UINT32_MAX;
    }
}

static PtcStatus
reader_pread(PtcReader *r, void *buf, size_t len, uint64_t offset,
             PtcError *error)
{
    uint8_t *p = buf;
    size_t left = len;

    if (r == NULL || r->fd < 0) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "reader is NULL");
        return PTC_ERR_INVALID_ARG;
    }
    if (offset > (uint64_t)INT64_MAX ||
        (uint64_t)left > (uint64_t)INT64_MAX - offset) {
        reader_set_error(error, PTC_ERR_FORMAT, "image offset overflow");
        return PTC_ERR_FORMAT;
    }
    while (left > 0) {
        ssize_t n = pread(r->fd, p, left, (off_t)offset);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            reader_set_error(error, PTC_ERR_IO,
                             "unable to read image: %s", strerror(errno));
            return PTC_ERR_IO;
        }
        if (n == 0) {
            reader_set_error(error, PTC_ERR_FORMAT, "truncated image");
            return PTC_ERR_FORMAT;
        }
        p += n;
        offset += (uint64_t)n;
        left -= (size_t)n;
    }
    return PTC_OK;
}

static PtcStatus
reader_validate_fs_info(const file_system_info *fs, PtcError *error)
{
    uint64_t calculated;

    if (fs->block_size == 0 || fs->block_size > MAX_BLOCK_SIZE) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: block_size (%u) is invalid or too large.",
                         fs->block_size);
        return PTC_ERR_FORMAT;
    }
    if (fs->totalblock == 0) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: totalblock is 0.");
        return PTC_ERR_FORMAT;
    }
    if (fs->totalblock > ULLONG_MAX - 7) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: totalblock value is too large.");
        return PTC_ERR_FORMAT;
    }
    if (fs->usedblocks > fs->totalblock) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: usedblocks (%llu) is larger than "
                         "totalblock (%llu).",
                         (unsigned long long)fs->usedblocks,
                         (unsigned long long)fs->totalblock);
        return PTC_ERR_FORMAT;
    }
    if (fs->totalblock > (uint64_t)LLONG_MAX ||
        fs->totalblock > (1024ULL * 1024 * 1024 * 1024 * 8ULL)) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: totalblock is excessively large.");
        return PTC_ERR_FORMAT;
    }
    if (mul_u64((uint64_t)fs->totalblock, fs->block_size, &calculated) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: totalblock * block_size overflow.");
        return PTC_ERR_FORMAT;
    }
    if (calculated > fs->device_size) {
        uint64_t overshoot = calculated - fs->device_size;
        if (overshoot >= fs->block_size) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: calculated filesystem size is "
                             "larger than device size.");
            return PTC_ERR_FORMAT;
        }
    }
    return PTC_OK;
}

static PtcStatus
reader_validate_options(const image_options *opts, PtcError *error)
{
    uint32_t expected;

    if (opts->image_version == 0) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: image_version is 0.");
        return PTC_ERR_FORMAT;
    }
    if (opts->bitmap_mode != BM_NONE &&
        opts->bitmap_mode != BM_BIT &&
        opts->bitmap_mode != BM_BYTE) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: unknown bitmap mode (%u).",
                         (unsigned int)opts->bitmap_mode);
        return PTC_ERR_FORMAT;
    }
    expected = checksum_size_for_mode(opts->checksum_mode);
    if (expected == UINT32_MAX) {
        reader_set_error(error, PTC_ERR_UNSUPPORTED,
                         "Unsupported image checksum mode (%u).",
                         (unsigned int)opts->checksum_mode);
        return PTC_ERR_UNSUPPORTED;
    }
    if (expected != opts->checksum_size) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: checksum_size (%u) does not match "
                         "checksum_mode (%u).",
                         opts->checksum_size,
                         (unsigned int)opts->checksum_mode);
        return PTC_ERR_FORMAT;
    }
    if (opts->checksum_mode != CSM_NONE &&
        opts->blocks_per_checksum == 0) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: blocks_per_checksum cannot be 0 "
                         "when checksum is enabled.");
        return PTC_ERR_FORMAT;
    }
    return PTC_OK;
}

static PtcStatus
reader_bitmap_declared_size(const file_system_info *fs,
                            const image_options *opts,
                            uint64_t *size, PtcError *error)
{
    switch (opts->bitmap_mode) {
    case BM_BIT:
        if (fs->totalblock > ULLONG_MAX - 7) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: bitmap size overflow.");
            return PTC_ERR_FORMAT;
        }
        *size = (fs->totalblock + 7) / 8 + CRC32_SIZE;
        return PTC_OK;
    case BM_BYTE:
        if (add_u64(fs->totalblock, BIT_MAGIC_SIZE, size) != 0) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: bitmap size overflow.");
            return PTC_ERR_FORMAT;
        }
        return PTC_OK;
    case BM_NONE:
        *size = 0;
        return PTC_OK;
    default:
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: unknown bitmap mode (%u).",
                         (unsigned int)opts->bitmap_mode);
        return PTC_ERR_FORMAT;
    }
}

#define PTC_READER_PREFIX_CHUNK_BLOCKS 4096ULL

static unsigned long
reader_word_mask(unsigned int bits)
{
    if (bits == 0)
        return 0;
    if (bits >= PTC_BITS_PER_WORD)
        return ~0UL;
    return (1UL << bits) - 1UL;
}

/* Count set bits in the logical block range [start, end). */
static uint64_t
reader_bitmap_count_range(const PtcReader *r, uint64_t start, uint64_t end)
{
    const unsigned int bits_per_word = PTC_BITS_PER_WORD;
    size_t first_word, last_word;
    unsigned int lo, hi;
    unsigned long mask;
    uint64_t count = 0;
    size_t w;

    if (start >= end)
        return 0;
    first_word = (size_t)(start / bits_per_word);
    last_word = (size_t)((end - 1) / bits_per_word);
    lo = (unsigned int)(start % bits_per_word);
    hi = (unsigned int)(end % bits_per_word);

    if (first_word == last_word) {
        mask = ~0UL;
        if (lo != 0)
            mask &= ~reader_word_mask(lo);
        if (hi != 0)
            mask &= reader_word_mask(hi);
        return (uint64_t)PTC_POPCOUNTL(r->bitmap->words[first_word] & mask);
    }

    mask = ~0UL;
    if (lo != 0)
        mask &= ~reader_word_mask(lo);
    count += (uint64_t)PTC_POPCOUNTL(r->bitmap->words[first_word] & mask);
    for (w = first_word + 1; w < last_word; w++)
        count += (uint64_t)PTC_POPCOUNTL(r->bitmap->words[w]);
    mask = hi == 0 ? ~0UL : reader_word_mask(hi);
    count += (uint64_t)PTC_POPCOUNTL(r->bitmap->words[last_word] & mask);
    return count;
}

static PtcStatus
reader_build_prefix(PtcReader *r, PtcError *error)
{
    uint64_t chunks, chunk;
    uint64_t total = 0;

    chunks = (r->total_blocks + PTC_READER_PREFIX_CHUNK_BLOCKS - 1) /
             PTC_READER_PREFIX_CHUNK_BLOCKS;
    if (chunks >= (uint64_t)(SIZE_MAX / sizeof(uint64_t)) - 1) {
        reader_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return PTC_ERR_NOMEM;
    }
    r->prefix_count = (size_t)chunks + 1;
    r->prefix = calloc(r->prefix_count, sizeof(*r->prefix));
    if (r->prefix == NULL) {
        reader_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return PTC_ERR_NOMEM;
    }
    for (chunk = 0; chunk < chunks; chunk++) {
        uint64_t start = chunk * PTC_READER_PREFIX_CHUNK_BLOCKS;
        uint64_t end = start + PTC_READER_PREFIX_CHUNK_BLOCKS;

        if (end > r->total_blocks)
            end = r->total_blocks;
        r->prefix[chunk] = total;
        total += reader_bitmap_count_range(r, start, end);
    }
    r->prefix[chunks] = total;
    return PTC_OK;
}

static PtcStatus
reader_parse_plain(PtcReader *r, uint64_t base, uint64_t payload_end,
                   int has_payload_end, PtcError *error)
{
    image_desc_v2 v2;
    file_system_info fs;
    image_options opts;
    char version[IMAGE_VERSION_SIZE + 1] = { 0 };
    char fs_name[FS_MAGIC_SIZE + 1] = { 0 };
    uint64_t header_size = 0;
    uint64_t bitmap_area_start;
    uint64_t declared_bitmap = 0;
    uint64_t declared_end;
    uint64_t limit = 0;
    int has_limit = 0;
    uint64_t data_offset;
    uint64_t used;
    uint64_t cs_count = 0;
    uint64_t data_bytes = 0;
    uint64_t data_end;
    uint32_t cs_size;
    uint32_t bps;
    PtcBitmap *bitmap = NULL;
    PtcStatus status;

    memset(&fs, 0, sizeof(fs));
    memset(&opts, 0, sizeof(opts));

    status = reader_pread(r, &v2, sizeof(v2), base, error);
    if (status != PTC_OK)
        return status;

    if (memcmp(v2.head.magic, IMAGE_MAGIC, IMAGE_MAGIC_SIZE) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT, "not a partclone image");
        return PTC_ERR_FORMAT;
    }
    memcpy(version, v2.head.version, IMAGE_VERSION_SIZE);

    if (memcmp(version, IMAGE_VERSION_0001, IMAGE_VERSION_SIZE) == 0) {
        image_desc_v1 v1;

        status = reader_pread(r, &v1, sizeof(v1), base, error);
        if (status != PTC_OK)
            return status;
        if (memcmp(v1.head.magic, IMAGE_MAGIC, IMAGE_MAGIC_SIZE) != 0) {
            reader_set_error(error, PTC_ERR_FORMAT, "not a partclone image");
            return PTC_ERR_FORMAT;
        }
        memcpy(fs.fs, v1.head.fs, FS_MAGIC_SIZE);
        fs.fs[FS_MAGIC_SIZE] = '\0';
        fs.block_size = (unsigned int)v1.fs_info.block_size;
        fs.device_size = v1.fs_info.device_size;
        fs.totalblock = v1.fs_info.totalblock;
        fs.superBlockUsedBlocks = v1.fs_info.usedblocks;
        fs.usedblocks = v1.fs_info.usedblocks;

        opts.feature_size = (uint32_t)sizeof(image_options_v1);
        opts.image_version = 0x0001;
        opts.checksum_mode = CSM_CRC32_0001;
        opts.checksum_size = CRC32_SIZE;
        opts.blocks_per_checksum = 1;
        opts.reseed_checksum = 0;
        opts.bitmap_mode = BM_BYTE;
        header_size = sizeof(v1);
    } else if (memcmp(version, IMAGE_VERSION_0002, IMAGE_VERSION_SIZE) == 0) {
        uint32_t crc;

        if (v2.head.endianess != ENDIAN_MAGIC) {
            reader_set_error(error, PTC_ERR_UNSUPPORTED,
                             "The image was created on an incompatible "
                             "architecture");
            return PTC_ERR_UNSUPPORTED;
        }
        init_crc32(&crc);
        crc = pc_crc32(crc, &v2, sizeof(v2) - CRC32_SIZE);
        if (crc != v2.crc) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid header checksum [0x%08X != 0x%08X]",
                             crc, v2.crc);
            return PTC_ERR_FORMAT;
        }
        memcpy(&fs, &v2.fs_info, sizeof(fs));
        fs.fs[FS_MAGIC_SIZE] = '\0';
        memcpy(&opts, &v2.options, sizeof(opts));
        header_size = sizeof(v2);
    } else {
        reader_set_error(error, PTC_ERR_UNSUPPORTED,
                         "The image version is not supported [%.4s]", version);
        return PTC_ERR_UNSUPPORTED;
    }

    status = reader_validate_fs_info(&fs, error);
    if (status != PTC_OK)
        return status;
    status = reader_validate_options(&opts, error);
    if (status != PTC_OK)
        return status;

    if (add_u64(base, header_size, &bitmap_area_start) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT, "image offset overflow");
        return PTC_ERR_FORMAT;
    }
    status = reader_bitmap_declared_size(&fs, &opts, &declared_bitmap, error);
    if (status != PTC_OK)
        return status;
    if (add_u64(bitmap_area_start, declared_bitmap, &declared_end) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT, "image offset overflow");
        return PTC_ERR_FORMAT;
    }

    if (has_payload_end) {
        limit = payload_end;
        has_limit = 1;
    } else if (r->has_file_size) {
        limit = r->file_size;
        has_limit = 1;
    }
    if (has_limit && declared_end > limit) {
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: declared bitmap size is larger than "
                         "the image payload.");
        return PTC_ERR_FORMAT;
    }

    /* Read the bitmap. */
    if (opts.bitmap_mode == BM_NONE) {
        bitmap = ptc_bitmap_new(fs.totalblock, 1, error);
        if (bitmap == NULL)
            return error != NULL && error->code != PTC_OK
                       ? error->code : PTC_ERR_NOMEM;
        data_offset = bitmap_area_start;
    } else if (opts.bitmap_mode == BM_BIT) {
        uint64_t packed_size = (fs.totalblock + 7) / 8;
        uint64_t cursor;
        uint32_t file_crc, crc;
        uint8_t *packed;
        uint64_t i;

        if (packed_size > (uint64_t)SIZE_MAX ||
            packed_size > (uint64_t)LONG_MAX) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: bitmap is too large.");
            return PTC_ERR_FORMAT;
        }
        packed = malloc((size_t)packed_size);
        if (packed == NULL) {
            reader_set_error(error, PTC_ERR_NOMEM, "not enough memory");
            return PTC_ERR_NOMEM;
        }
        status = reader_pread(r, packed, (size_t)packed_size,
                              bitmap_area_start, error);
        if (status != PTC_OK) {
            free(packed);
            return status;
        }
        cursor = bitmap_area_start + packed_size;
        status = reader_pread(r, &file_crc, CRC32_SIZE, cursor, error);
        if (status != PTC_OK) {
            free(packed);
            return status;
        }
        init_crc32(&crc);
        crc = pc_crc32(crc, packed, (long)packed_size);
        if (crc != file_crc) {
            free(packed);
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: bitmap CRC mismatch");
            return PTC_ERR_FORMAT;
        }
        bitmap = ptc_bitmap_new(fs.totalblock, 0, error);
        if (bitmap == NULL) {
            free(packed);
            return error != NULL && error->code != PTC_OK
                       ? error->code : PTC_ERR_NOMEM;
        }
        for (i = 0; i < fs.totalblock; i++) {
            if ((packed[i / 8] & (uint8_t)(1u << (i % 8))) != 0)
                ptc_bitmap_set(bitmap, i, NULL);
        }
        free(packed);
        data_offset = cursor + CRC32_SIZE;
    } else { /* BM_BYTE */
        uint64_t cursor = bitmap_area_start;
        uint64_t left = fs.totalblock;
        uint64_t base_bit = 0;
        uint8_t buf[16384];
        char bitmagic[BIT_MAGIC_SIZE];

        bitmap = ptc_bitmap_new(fs.totalblock, 0, error);
        if (bitmap == NULL)
            return error != NULL && error->code != PTC_OK
                       ? error->code : PTC_ERR_NOMEM;
        while (left > 0) {
            size_t chunk = left < sizeof(buf) ? (size_t)left : sizeof(buf);
            status = reader_pread(r, buf, chunk, cursor, error);
            if (status != PTC_OK) {
                ptc_bitmap_free(bitmap);
                return status;
            }
            for (size_t j = 0; j < chunk; j++) {
                if (buf[j] == 1)
                    ptc_bitmap_set(bitmap, base_bit + j, NULL);
            }
            cursor += chunk;
            base_bit += chunk;
            left -= chunk;
        }
        status = reader_pread(r, bitmagic, sizeof(bitmagic), cursor, error);
        if (status != PTC_OK) {
            ptc_bitmap_free(bitmap);
            return status;
        }
        if (memcmp(bitmagic, BIT_MAGIC, BIT_MAGIC_SIZE) != 0) {
            ptc_bitmap_free(bitmap);
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: bad bitmap magic");
            return PTC_ERR_FORMAT;
        }
        data_offset = cursor + BIT_MAGIC_SIZE;
    }

    used = ptc_bitmap_get_used_count(bitmap);
    cs_size = (opts.checksum_mode == CSM_NONE) ? 0 : opts.checksum_size;
    bps = cs_size > 0 ? opts.blocks_per_checksum : 0;
    if (cs_size > 0 && bps > 0) {
        uint64_t adjusted;
        if (add_u64(used, bps - 1, &adjusted) != 0) {
            ptc_bitmap_free(bitmap);
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: checksum count overflow.");
            return PTC_ERR_FORMAT;
        }
        cs_count = adjusted / bps;
    }
    {
        uint64_t data_part = 0, cs_part = 0;
        if (mul_u64(used, fs.block_size, &data_part) != 0 ||
            mul_u64(cs_count, cs_size, &cs_part) != 0 ||
            add_u64(data_part, cs_part, &data_bytes) != 0 ||
            add_u64(data_offset, data_bytes, &data_end) != 0) {
            ptc_bitmap_free(bitmap);
            reader_set_error(error, PTC_ERR_FORMAT,
                             "Invalid image: data extent overflow.");
            return PTC_ERR_FORMAT;
        }
    }
    if (has_limit && data_end > limit) {
        ptc_bitmap_free(bitmap);
        reader_set_error(error, PTC_ERR_FORMAT,
                         "Invalid image: data is larger than the image "
                         "payload.");
        return PTC_ERR_FORMAT;
    }

    memcpy(fs_name, fs.fs, FS_MAGIC_SIZE);
    fs_name[FS_MAGIC_SIZE] = '\0';
    snprintf(r->filesystem, sizeof(r->filesystem), "%s", fs_name);
    r->block_size = fs.block_size;
    r->blocks_per_cs = bps;
    r->checksum_size = cs_size;
    r->total_blocks = fs.totalblock;
    r->used_blocks = used;
    r->device_size = fs.device_size;
    r->data_offset = data_offset;
    r->bitmap = bitmap;

    status = reader_build_prefix(r, error);
    if (status != PTC_OK) {
        ptc_bitmap_free(r->bitmap);
        r->bitmap = NULL;
        return status;
    }
    return PTC_OK;
}

PtcReader *
ptc_reader_new(const char *image_path, PtcError *error)
{
    PtcReader *r;
    struct stat st;
    image_desc_v2 probe;
    char version[IMAGE_VERSION_SIZE + 1] = { 0 };
    PtcStatus status;

    ptc_error_clear(error);
    if (image_path == NULL || image_path[0] == '\0') {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "image path is NULL");
        return NULL;
    }

    r = calloc(1, sizeof(*r));
    if (r == NULL) {
        reader_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return NULL;
    }
    r->fd = -1;
    r->path = strdup(image_path);
    if (r->path == NULL) {
        reader_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        free(r);
        return NULL;
    }
    r->fd = open(image_path, O_RDONLY);
    if (r->fd < 0) {
        reader_set_error(error, PTC_ERR_IO, "unable to open %s: %s",
                         image_path, strerror(errno));
        goto fail;
    }
    if (fstat(r->fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0) {
        r->has_file_size = 1;
        r->file_size = (uint64_t)st.st_size;
    }

    status = reader_pread(r, &probe, sizeof(probe), 0, error);
    if (status != PTC_OK)
        goto fail;
    if (memcmp(probe.head.magic, IMAGE_MAGIC, IMAGE_MAGIC_SIZE) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT, "not a partclone image");
        goto fail;
    }
    memcpy(version, probe.head.version, IMAGE_VERSION_SIZE);

    if (memcmp(version, IMAGE_VERSION_0001, IMAGE_VERSION_SIZE) == 0 ||
        memcmp(version, IMAGE_VERSION_0002, IMAGE_VERSION_SIZE) == 0) {
        status = reader_parse_plain(r, 0, 0, 0, error);
    } else {
        reader_set_error(error, PTC_ERR_UNSUPPORTED,
                         "The image version is not supported [%.4s]", version);
        status = PTC_ERR_UNSUPPORTED;
    }
    if (status != PTC_OK)
        goto fail;
    return r;

fail:
    ptc_reader_free(r);
    return NULL;
}

PtcReader *
ptc_reader_new_from_image(const PtcImage *image, PtcError *error)
{
    const char *path;

    ptc_error_clear(error);
    if (image == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "image is NULL");
        return NULL;
    }
    path = ptc_image_get_path(image);
    if (path == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG,
                         "image has no file path");
        return NULL;
    }
    return ptc_reader_new(path, error);
}

void
ptc_reader_free(PtcReader *self)
{
    if (self == NULL)
        return;
    if (self->fd >= 0)
        close(self->fd);
    free(self->path);
    ptc_bitmap_free(self->bitmap);
    free(self->prefix);
    free(self);
}

const PtcBitmap *
ptc_reader_get_bitmap(const PtcReader *self)
{
    return self != NULL ? self->bitmap : NULL;
}

uint32_t
ptc_reader_get_block_size(const PtcReader *self)
{
    return self != NULL ? self->block_size : 0;
}

uint64_t
ptc_reader_get_total_blocks(const PtcReader *self)
{
    return self != NULL ? self->total_blocks : 0;
}

uint64_t
ptc_reader_get_used_blocks(const PtcReader *self)
{
    return self != NULL ? self->used_blocks : 0;
}

uint64_t
ptc_reader_get_device_size(const PtcReader *self)
{
    return self != NULL ? self->device_size : 0;
}

const char *
ptc_reader_get_filesystem(const PtcReader *self)
{
    return self != NULL ? self->filesystem : NULL;
}

static int
reader_bit_is_set(const PtcReader *r, uint64_t block)
{
    size_t word = (size_t)(block / PTC_BITS_PER_WORD);
    unsigned int bit = (unsigned int)(block % PTC_BITS_PER_WORD);

    return (int)((r->bitmap->words[word] >> bit) & 1UL);
}

static uint64_t
reader_rank_before(const PtcReader *r, uint64_t block)
{
    uint64_t chunk;
    uint64_t start;
    uint64_t rank;

    if (block == 0)
        return 0;
    chunk = block / PTC_READER_PREFIX_CHUNK_BLOCKS;
    start = chunk * PTC_READER_PREFIX_CHUNK_BLOCKS;
    rank = r->prefix[chunk];
    rank += reader_bitmap_count_range(r, start, block);
    return rank;
}

/* Return the number of consecutive blocks starting at @block whose bitmap
 * state equals @want_set, capped at @max_blocks and the end of the image. */
static uint64_t
reader_bit_run(const PtcReader *r, uint64_t block, uint64_t max_blocks,
               int want_set)
{
    uint64_t done = 0;

    while (done < max_blocks && block + done < r->total_blocks) {
        uint64_t cur = block + done;
        size_t word_index = (size_t)(cur / PTC_BITS_PER_WORD);
        unsigned int bit_index = (unsigned int)(cur % PTC_BITS_PER_WORD);
        uint64_t avail = PTC_BITS_PER_WORD - bit_index;
        uint64_t left = max_blocks - done;
        unsigned long mask;
        unsigned long bits;
        uint64_t run;

        if (left < avail)
            avail = left;
        if (r->total_blocks - cur < avail)
            avail = r->total_blocks - cur;
        if (avail == 0)
            break;

        mask = reader_word_mask((unsigned int)avail);
        bits = (r->bitmap->words[word_index] >> bit_index) & mask;
        if (!want_set)
            bits = (~bits) & mask;
        if (bits == mask) {
            done += avail;
            continue;
        }

        run = 0;
        while (run < avail && (bits & (1UL << run)) != 0)
            run++;
        done += run;
        break;
    }
    return done;
}

static PtcStatus
reader_block_offset(const PtcReader *r, uint64_t block, uint64_t *offset,
                    PtcError *error)
{
    uint64_t rank = reader_rank_before(r, block);
    uint64_t off = r->data_offset;
    uint64_t tmp;

    if (r->checksum_size > 0 && r->blocks_per_cs > 0) {
        if (mul_u64(rank / r->blocks_per_cs, r->checksum_size, &tmp) != 0 ||
            add_u64(off, tmp, &off) != 0) {
            reader_set_error(error, PTC_ERR_FORMAT,
                             "image block offset overflow");
            return PTC_ERR_FORMAT;
        }
    }
    if (mul_u64(rank, r->block_size, &tmp) != 0 ||
        add_u64(off, tmp, &off) != 0) {
        reader_set_error(error, PTC_ERR_FORMAT, "image block offset overflow");
        return PTC_ERR_FORMAT;
    }
    *offset = off;
    return PTC_OK;
}

static PtcStatus
reader_read_blocks_impl(PtcReader *r, uint64_t block_index,
                        uint64_t block_count, uint8_t *out, PtcError *error)
{
    uint64_t done = 0;

    while (done < block_count) {
        uint64_t block = block_index + done;
        uint64_t left = block_count - done;
        uint64_t run;
        uint64_t offset;
        PtcStatus status;

        if (!reader_bit_is_set(r, block)) {
            run = reader_bit_run(r, block, left, 0);
            if (run == 0)
                run = 1;
            memset(out + (size_t)done * r->block_size, 0,
                   (size_t)run * r->block_size);
            done += run;
            continue;
        }

        run = reader_bit_run(r, block, left, 1);
        if (run == 0)
            run = 1;
        if (r->checksum_size > 0 && r->blocks_per_cs > 0) {
            uint64_t rank = reader_rank_before(r, block);
            uint64_t until_cs = r->blocks_per_cs -
                                (rank % r->blocks_per_cs);
            if (run > until_cs)
                run = until_cs;
        }
        status = reader_block_offset(r, block, &offset, error);
        if (status != PTC_OK)
            return status;
        status = reader_pread(r, out + (size_t)done * r->block_size,
                              (size_t)run * r->block_size, offset, error);
        if (status != PTC_OK)
            return status;
        done += run;
    }
    return PTC_OK;
}

PtcStatus
ptc_reader_read_blocks(PtcReader *self, uint64_t block_index,
                       uint64_t block_count, void *buffer, PtcError *error)
{
    uint64_t size;

    ptc_error_clear(error);
    if (self == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "reader is NULL");
        return PTC_ERR_INVALID_ARG;
    }
    if (block_count == 0)
        return PTC_OK;
    if (buffer == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "buffer is NULL");
        return PTC_ERR_INVALID_ARG;
    }
    if (block_index >= self->total_blocks ||
        block_count > self->total_blocks - block_index) {
        reader_set_error(error, PTC_ERR_INVALID_ARG,
                         "block range %llu+%llu is out of range (%llu blocks)",
                         (unsigned long long)block_index,
                         (unsigned long long)block_count,
                         (unsigned long long)self->total_blocks);
        return PTC_ERR_INVALID_ARG;
    }
    if (mul_u64(block_count, self->block_size, &size) != 0 ||
        size > (uint64_t)SIZE_MAX) {
        reader_set_error(error, PTC_ERR_INVALID_ARG,
                         "read size is too large");
        return PTC_ERR_INVALID_ARG;
    }
    return reader_read_blocks_impl(self, block_index, block_count, buffer,
                                   error);
}

PtcStatus
ptc_reader_read(PtcReader *self, uint64_t offset, void *buffer,
                size_t length, size_t *bytes_read, PtcError *error)
{
    uint8_t *out = buffer;
    uint8_t *block_buf = NULL;
    uint64_t remaining;
    size_t done = 0;
    PtcStatus status = PTC_OK;

    ptc_error_clear(error);
    if (bytes_read != NULL)
        *bytes_read = 0;
    if (self == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "reader is NULL");
        return PTC_ERR_INVALID_ARG;
    }
    if (length > 0 && buffer == NULL) {
        reader_set_error(error, PTC_ERR_INVALID_ARG, "buffer is NULL");
        return PTC_ERR_INVALID_ARG;
    }
    if (offset >= self->device_size || length == 0)
        return PTC_OK;
    remaining = self->device_size - offset;
    if ((uint64_t)length > remaining)
        length = (size_t)remaining;
    remaining = length;

    while (remaining > 0) {
        uint64_t block = offset / self->block_size;
        uint32_t in_block = (uint32_t)(offset % self->block_size);

        if (block >= self->total_blocks) {
            memset(out, 0, (size_t)remaining);
            out += remaining;
            done += (size_t)remaining;
            offset += remaining;
            remaining = 0;
            break;
        }

        if (in_block == 0 && remaining >= self->block_size) {
            uint64_t blocks = remaining / self->block_size;
            uint64_t bytes;
            if (blocks > self->total_blocks - block)
                blocks = self->total_blocks - block;
            bytes = blocks * self->block_size;
            status = reader_read_blocks_impl(self, block, blocks, out, error);
            if (status != PTC_OK)
                goto out;
            out += (size_t)bytes;
            offset += bytes;
            remaining -= bytes;
            done += (size_t)bytes;
        } else {
            uint64_t block_bytes = (uint64_t)self->block_size - in_block;
            size_t chunk;

            if (block_bytes > remaining)
                block_bytes = remaining;
            chunk = (size_t)block_bytes;
            if (block_buf == NULL) {
                block_buf = malloc(self->block_size);
                if (block_buf == NULL) {
                    reader_set_error(error, PTC_ERR_NOMEM,
                                     "not enough memory");
                    status = PTC_ERR_NOMEM;
                    goto out;
                }
            }
            status = reader_read_blocks_impl(self, block, 1, block_buf, error);
            if (status != PTC_OK)
                goto out;
            memcpy(out, block_buf + in_block, chunk);
            out += chunk;
            offset += chunk;
            remaining -= chunk;
            done += chunk;
        }
    }

out:
    free(block_buf);
    if (bytes_read != NULL)
        *bytes_read = done;
    return status;
}
