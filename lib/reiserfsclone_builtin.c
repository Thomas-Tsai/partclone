/**
 * reiserfsclone_builtin.c - part of Partclone project
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * read reiserfs super block and bitmap
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <stdint.h>
#include <malloc.h>
#include <stdarg.h>
#include <getopt.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <linux/types.h>
#include <limits.h>
#include <endian.h>

#include "partclone.h"
#include "reiserfsclone.h"
#include "progress.h"
#include "fs_common.h"

#define MIN_REISERFS_BLOCK_SIZE 512 // Smallest supported ReiserFS block size
#define MAX_REISERFS_BLOCK_SIZE 4096 // Largest supported ReiserFS block size

#define REISERFS_DISK_OFFSET (64 * 1024)	// super block offset of the standard (3.6) disk format
#define REISERFS_OLD_DISK_OFFSET (8 * 1024)	// super block offset of the old (3.5) disk format

#define REISERFS_3_5_MAGIC "ReIsErFs"
#define REISERFS_3_6_MAGIC "ReIsEr2Fs"
#define REISERFS_JR_MAGIC "ReIsEr3Fs"

#define FS_CLEAN 1	// cleanly umounted
#define FS_DIRTY 2

/// journal parameters of the on-disk super block
struct reiserfs_journal_params {
	uint32_t jp_journal_1st_block;	// (le32)
	uint32_t jp_journal_dev;	// (le32)
	uint32_t jp_orig_journal_size;	// (le32)
	uint32_t jp_journal_trans_max;	// (le32)
	uint32_t jp_journal_magic;	// (le32)
	uint32_t jp_journal_max_batch;	// (le32)
	uint32_t jp_journal_max_commit_age;	// (le32)
	uint32_t jp_journal_max_trans_age;	// (le32)
} __attribute__((packed));

/// first (3.5-era) structure of the on-disk super block, 76 bytes
struct reiserfs_super_v1 {
	uint32_t sb_block_count;	// number of blocks on data device (le32)
	uint32_t sb_free_blocks;	// free blocks count (le32)
	uint32_t sb_root_block;	// root of the tree (le32)
	struct reiserfs_journal_params sb_journal;
	uint16_t sb_blocksize;	// (le16)
	uint16_t sb_oid_maxsize;	// (le16)
	uint16_t sb_oid_cursize;	// (le16)
	uint16_t sb_umount_state;	// 1 when cleanly umounted, 2 otherwise (le16)
	char     sb_magic[10];		// "ReIsErFs", "ReIsEr2Fs" or "ReIsEr3Fs"
	uint16_t sb_fs_state;		// (le16)
	uint32_t sb_hash_function_code;	// (le32)
	uint16_t sb_tree_height;	// (le16)
	uint16_t sb_bmap_nr;		// amount of bitmap blocks (le16)
	uint16_t sb_format;		// (le16)
	uint16_t sb_reserved_for_journal;	// (le16)
} __attribute__((packed));

static int                  fs_device;
static struct reiserfs_super_v1 sb;
static uint32_t             block_size;
static uint64_t             sb_offset;	// byte offset of the super block
static int                  spread_bitmaps;	// bitmap blocks are spread over the disk

/// read exactly size bytes at offset, returns 0 on success
static int read_at(void *buf, size_t size, uint64_t offset)
{
	unsigned char *p = buf;
	size_t done = 0;

	while (done < size) {
		ssize_t r = pread(fs_device, p + done, size - done, (off_t)(offset + done));
		if (r <= 0)
			return -1;
		done += (size_t)r;
	}
	return 0;
}

static int has_reiserfs_magic(const char *magic)
{
	return !strncmp(magic, REISERFS_3_5_MAGIC, strlen(REISERFS_3_5_MAGIC)) ||
	       !strncmp(magic, REISERFS_3_6_MAGIC, strlen(REISERFS_3_6_MAGIC)) ||
	       !strncmp(magic, REISERFS_JR_MAGIC, strlen(REISERFS_JR_MAGIC));
}

/// block number of bitmap block bmap (in fs blocks)
static uint64_t bitmap_blocknr(uint64_t bmap, uint64_t sb_blocknr)
{
	if (bmap == 0)
		return sb_blocknr + 1;	// the first bitmap block follows the super block
	if (spread_bitmaps)
		return bmap * (uint64_t)block_size * 8;
	return sb_blocknr + 1 + bmap;	// old format: bitmap blocks are consecutive
}

/// test bit in on-disk bitmap block data (bit 1 = block used)
static int reiserfs_bit_test(const unsigned char *data, uint64_t bit)
{
	return (data[bit >> 3] >> (bit & 7)) & 1;
}

/// open device
static int fs_open(char* device){
	uint64_t sb_blocknr;

	if ((fs_device = open(device, O_RDONLY)) < 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Couldn't create device abstraction for %s.\n", __FILE__, device);
		return -1;
	}

	// standard (3.6) super block at 64KiB, fall back to old (3.5) at 8KiB
	sb_offset = REISERFS_DISK_OFFSET;
	if (read_at(&sb, sizeof(sb), sb_offset) || !has_reiserfs_magic(sb.sb_magic)) {
		sb_offset = REISERFS_OLD_DISK_OFFSET;
		if (read_at(&sb, sizeof(sb), sb_offset) || !has_reiserfs_magic(sb.sb_magic)) {
			log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Couldn't open filesystem on %s.\n", __FILE__, device);
			close(fs_device);
			return -1;
		}
	}

	block_size = (uint32_t)le16toh(sb.sb_blocksize);
	sb_blocknr = sb_offset / block_size;

	// In the old disk format the super block lives in block 2 and the
	// bitmap blocks are consecutive; otherwise they are spread over the disk.
	spread_bitmaps = (sb_blocknr != 2);

	if(fs_opt.ignore_fschk){
		log_mesg(1, 0, 0, fs_opt.debug, "%s: Ignore filesystem check\n", __FILE__);
	}else{
		if (le16toh(sb.sb_umount_state) != FS_CLEAN) {
			log_mesg(0, 1, 1, fs_opt.debug, "%s: Filesystem isn't in valid state. May be it is not cleanly unmounted.\n\n", __FILE__);
			// This is a warning, not a fatal error for partclone. Continue.
		}
	}
	return 0; // Success
}

/// close device
static void fs_close(){
	close(fs_device);
}

void read_bitmap(char* device, file_system_info fs_info, unsigned long* bitmap, int pui)
{
	unsigned char      *bmap_data = NULL;
	unsigned long long blk, bused = 0, bfree = 0;
	uint32_t           total_blocks, free_blocks;
	uint16_t           bmap_nr;
	uint64_t           sb_blocknr, bmap, bnr;
	int start = 0;
	int bit_size = 1;
	int done = 0;

	if (fs_open(device) != 0) {
		return; // Abort
	}

	// Initialize bitmap based on fs_info.totalblock
	pc_init_bitmap(bitmap, 0xFF, fs_info.totalblock);

	total_blocks = le32toh(sb.sb_block_count);
	if (fs_info.totalblock == 0 || (unsigned long long)total_blocks != fs_info.totalblock) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Total block count mismatch or invalid: fs_info.totalblock=%llu, sb_block_count=%u.\n",
			 fs_info.totalblock, total_blocks);
		fs_close();
		return;
	}

	bmap_nr = le16toh(sb.sb_bmap_nr);
	if (bmap_nr == 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Invalid bitmap block count in superblock: %u.\n", bmap_nr);
		fs_close();
		return;
	}

	sb_blocknr = sb_offset / block_size;

	bmap_data = (unsigned char*)malloc(block_size);
	if (!bmap_data) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Failed to allocate bitmap block buffer.\n");
		fs_close();
		return;
	}

	/// init progress
	progress_bar   bprog;	/// progress_bar structure defined in progress.h
	progress_init(&bprog, start, fs_info.totalblock, fs_info.totalblock, BITMAP, bit_size); // Use fs_info.totalblock for progress

	for (bmap = 0; bmap < bmap_nr; bmap++) {

		bnr = bitmap_blocknr(bmap, sb_blocknr);
		if (bnr >= total_blocks) {
			log_mesg(0, 1, 1, fs_opt.debug, "ERROR: bitmap block %llu out of range (%u).\n", bnr, total_blocks);
			free(bmap_data);
			fs_close();
			return;
		}
		if (read_at(bmap_data, block_size, bnr * (uint64_t)block_size)) {
			log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Failed to read bitmap block %llu.\n", bnr);
			free(bmap_data);
			fs_close();
			return;
		}

		for (blk = bmap * (uint64_t)block_size * 8; blk < (bmap + 1) * (uint64_t)block_size * 8 && blk < fs_info.totalblock; blk++) {

			uint64_t offset = blk % ((uint64_t)block_size * 8);

			log_mesg(3, 0, 0, fs_opt.debug, "%s: block totalblock %llu\n", __FILE__, fs_info.totalblock);
			log_mesg(3, 0, 0, fs_opt.debug, "%s: block bitmap check %llu\n", __FILE__, blk);
			if(reiserfs_bit_test(bmap_data, offset)){
				bused++;
				pc_set_bit(blk, bitmap, fs_info.totalblock);
			}else{
				bfree++;
				pc_clear_bit(blk, bitmap, fs_info.totalblock);
			}
			/// update progress
			update_pui(&bprog, blk, blk, done);
		}
	}

	free_blocks = le32toh(sb.sb_free_blocks);
	if(bfree != free_blocks)
		log_mesg(0, 1, 1, fs_opt.debug, "%s: bitmap free count err, free:%llu (from map), expected:%u (from sb)\n", __FILE__, bfree, free_blocks);

	free(bmap_data);
	fs_close();
	/// update progress
	update_pui(&bprog, 1, 1, 1);
}

void read_super_blocks(char* device, file_system_info* fs_info)
{
	if (fs_open(device) != 0) {
		return; // Abort
	}
	strncpy(fs_info->fs, reiserfs_MAGIC, FS_MAGIC_SIZE);
	fs_info->block_size  = block_size;

	if (fs_info->block_size < MIN_REISERFS_BLOCK_SIZE || fs_info->block_size > MAX_REISERFS_BLOCK_SIZE || (fs_info->block_size & (fs_info->block_size - 1)) != 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Invalid block size detected in superblock: %u.\n", fs_info->block_size);
		fs_close();
		return;
	}

	fs_info->totalblock  = le32toh(sb.sb_block_count);

	if (fs_info->totalblock == 0 || fs_info->totalblock > ULLONG_MAX / fs_info->block_size) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Maliciously large or zero total blocks detected in superblock: %llu. Max allowed for device size: %llu\n", fs_info->totalblock, ULLONG_MAX / fs_info->block_size);
		fs_close();
		return;
	}

	fs_info->device_size = fs_info->block_size * fs_info->totalblock;
	fs_info->usedblocks  = fs_info->totalblock - le32toh(sb.sb_free_blocks);
	fs_info->superBlockUsedBlocks = fs_info->usedblocks;
	fs_close();
}
