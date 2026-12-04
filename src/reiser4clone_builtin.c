/**
 * reiser4clone_builtin.c - part of Partclone project
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * read reiser4 super block and bitmap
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
#include "reiser4clone.h"
#include "progress.h"
#include "fs_common.h"

#define MAX_REISER4_TOTAL_BLOCKS (1ULL << 40) // Max total blocks (approx 512TB @ 512B/block) to prevent DoS/memory exhaustion
#define MIN_REISER4_BLOCK_SIZE 512 // Smallest supported Reiser4 block size
#define MAX_REISER4_BLOCK_SIZE 65536 // Largest supported Reiser4 block size (64KB)

#define REISER4_MASTER_OFFSET 65536	// master super block offset in bytes
#define REISER4_MASTER_MAGIC "ReIsEr4"
#define REISER4_FORMAT40_MAGIC "ReIsEr40FoRmAt"
#define REISER4_STATUS_MAGIC "ReiSeR4StATusBl"
#define REISER4_BMAP_CHECKSUM_SIZE 4	// adler32 at the beginning of each bitmap block, followed by the bitmap data

/// reiser4 filesystem status (on-disk values of the status block)
enum reiser4_fs_status {
	FS_OK = 0,
	FS_CORRUPTED = 1,
	FS_DAMAGED = 2,
	FS_DESTROYED = 4,
	FS_IOERROR = 8
};

/// master super block, at REISER4_MASTER_OFFSET bytes on disk
struct reiser4_master_sb {
	char     ms_magic[16];	// "ReIsEr4"
	uint16_t ms_format;	// disk format plugin id (le16)
	uint16_t ms_blksize;	// filesystem block size (le16)
	char     ms_uuid[16];
	char     ms_label[16];
} __attribute__((packed));

/// format40 disk super block (512 bytes), one block after the master
struct reiser4_format40_super {
	uint64_t block_count;	// number of blocks in filesystem (le64)
	uint64_t free_blocks;	// number of free blocks (le64)
	uint64_t root_block;	// filesystem tree root block (le64)
	uint64_t oid;		// smallest free objectid (le64)
	uint64_t file_count;	// number of files (le64)
	uint64_t flushes;	// number of times super block was flushed (le64)
	uint32_t mkfs_id;	// unique identifier of fs (le32)
	char     magic[16];	// "ReIsEr40FoRmAt" (le32)
	uint16_t tree_height;	// height of filesystem tree (le16)
	uint16_t formatting_policy;
	uint64_t flags;
	uint32_t version;	// on-disk format version number (le32)
	uint32_t node_pid;	// node plugin id (le32)
	char     not_used[424];
} __attribute__((packed));

/// status block, master block + 5
struct reiser4_status_sb {
	char     ss_magic[16];	// "ReiSeR4StATusBl"
	uint64_t ss_status;	// current FS state (le64)
	uint64_t ss_extended;	// extended status flags (le64)
	uint64_t ss_stack[10];	// stack trace of last error (le64)
	char     ss_message[256];
} __attribute__((packed));

static int                  fs_device;
static struct reiser4_master_sb      ms;
static struct reiser4_format40_super format40;
static uint32_t             block_size;

/// adler32 checksum of bitmap block data (RFC 1950)
static uint32_t adler32(const unsigned char *data, size_t len)
{
	uint32_t a = 1, b = 0;
	size_t i;

	for (i = 0; i < len; i++) {
		a = (a + data[i]) % 65521;
		b = (b + a) % 65521;
	}
	return (b << 16) | a;
}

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

/// block number of bitmap block bmap (in fs blocks)
static uint64_t bitmap_blocknr(uint64_t bmap, uint64_t bits_per_bmap, uint64_t master_blocknr)
{
	if (bmap == 0)
		return master_blocknr + 2; // first bitmap block follows the format40 super block
	return bmap * bits_per_bmap;
}

/// test bit in on-disk bitmap block data (bit 1 = block used)
static int reiser4_bit_test(const unsigned char *data, uint64_t bit)
{
	return (data[bit >> 3] >> (bit & 7)) & 1;
}

/// open device
static int fs_open(char* device){
	uint64_t master_blocknr;
	struct reiser4_status_sb status;
	unsigned long long state = FS_OK, extended = 0;

	if ((fs_device = open(device, O_RDONLY)) < 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Cannot open the partition (%s).\n", __FILE__, device);
		return -1;
	}

	if (read_at(&ms, sizeof(ms), REISER4_MASTER_OFFSET)) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Cannot read master super block on %s.\n", __FILE__, device);
		close(fs_device);
		return -1;
	}

	if (strncmp(ms.ms_magic, REISER4_MASTER_MAGIC, strlen(REISER4_MASTER_MAGIC))) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: No reiser4 master magic on %s.\n", __FILE__, device);
		close(fs_device);
		return -1;
	}

	block_size = (uint32_t)le16toh(ms.ms_blksize);
	if (block_size < MIN_REISER4_BLOCK_SIZE || block_size > MAX_REISER4_BLOCK_SIZE || (block_size & (block_size - 1)) != 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Invalid block size detected in master super block: %u.\n", __FILE__, block_size);
		close(fs_device);
		return -1;
	}

	// master block nr in fs blocks; format40 super block follows, then
	// the first bitmap block, journal header/footer and the status block
	master_blocknr = REISER4_MASTER_OFFSET / block_size;

	if (read_at(&format40, sizeof(format40), (master_blocknr + 1) * (uint64_t)block_size)) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Cannot read format40 super block on %s.\n", __FILE__, device);
		close(fs_device);
		return -1;
	}

	if (strncmp(format40.magic, REISER4_FORMAT40_MAGIC, strlen(REISER4_FORMAT40_MAGIC))) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: No format40 magic on %s.\n", __FILE__, device);
		close(fs_device);
		return -1;
	}

	if (read_at(&status, sizeof(status), (master_blocknr + 5) * (uint64_t)block_size)) {
		log_mesg(0, 1, 1, fs_opt.debug, "%s: ERROR: Cannot read status block on %s.\n", __FILE__, device);
		close(fs_device);
		return -1;
	}

	if (strncmp(status.ss_magic, REISER4_STATUS_MAGIC, strlen(REISER4_STATUS_MAGIC))) {
		log_mesg(1, 0, 0, fs_opt.debug, "%s: wrong magic in status block, filesystem status unknown\n", __FILE__);
	} else {
		state = le64toh(status.ss_status);
		extended = le64toh(status.ss_extended);
	}

	if(fs_opt.ignore_fschk){
		log_mesg(1, 0, 0, fs_opt.debug, "%s: Ignore filesystem check\n", __FILE__);
	}else{

		if (!state)
			log_mesg(1, 0, 0, fs_opt.debug, "%s: REISER4: FS marked consistent\n", __FILE__);

		if (state)
			log_mesg(3, 0, 0, fs_opt.debug, "%s: REISER4: stat : %i\n", __FILE__, state);

		if (state != FS_OK) {
			log_mesg(0, 1, 1, fs_opt.debug, "%s: Filesystem isn't in valid state. May be it is not cleanly unmounted.\n\n", __FILE__);
		}

		if (extended)
			log_mesg(3, 0, 0, fs_opt.debug, "%s: Extended status: %0xllx\n", extended, __FILE__);

	}
	return 0; // Success
}

/// close device
static void fs_close(){
	close(fs_device);
}

void read_bitmap(char* device, file_system_info fs_info, unsigned long* bitmap, int pui)
{
	unsigned char          *bmap_data = NULL;
	unsigned long long     bit, block, bused = 0, bfree = 0;
	uint64_t               total_blocks, bits_per_bmap, master_blocknr;
	uint64_t               bmap;
	int start = 0;
	int bit_size = 1;

	if (fs_open(device) != 0) {
		return; // Abort
	}

	// Initialize partclone's bitmap based on fs_info.totalblock (which is already validated in read_super_blocks)
	pc_init_bitmap(bitmap, 0xFF, fs_info.totalblock);

	total_blocks = le64toh(format40.block_count);
	if (total_blocks == 0 || total_blocks > MAX_REISER4_TOTAL_BLOCKS || total_blocks != fs_info.totalblock) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Maliciously large, zero, or inconsistent total blocks from format: %llu. Expected: %llu\n",
			 total_blocks, fs_info.totalblock);
		fs_close();
		return;
	}

	bits_per_bmap = (uint64_t)(block_size - REISER4_BMAP_CHECKSUM_SIZE) * 8;
	master_blocknr = REISER4_MASTER_OFFSET / block_size;

	bmap_data = (unsigned char*)malloc(block_size);
	if (!bmap_data) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Failed to allocate bitmap block buffer.\n");
		fs_close();
		return;
	}

	/// init progress
	progress_bar   prog;	/// progress_bar structure defined in progress.h
	progress_init(&prog, start, fs_info.totalblock, fs_info.totalblock, BITMAP, bit_size);

	for(bit = 0; bit < total_blocks; bit++){
		uint64_t offset;

		// (re)load the bitmap block when crossing into the next one
		if (bit == 0 || bit % bits_per_bmap == 0) {
			uint64_t bnr, stored_crc, cacl_crc;

			bmap = bit / bits_per_bmap;
			bnr = bitmap_blocknr(bmap, bits_per_bmap, master_blocknr);
			if (bnr >= total_blocks) {
				log_mesg(0, 1, 1, fs_opt.debug, "ERROR: bitmap block %llu out of range (%llu).\n",
					 bnr, total_blocks);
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

			stored_crc = (uint64_t)le32toh(*(uint32_t*)bmap_data);
			cacl_crc = adler32(bmap_data + REISER4_BMAP_CHECKSUM_SIZE, block_size - REISER4_BMAP_CHECKSUM_SIZE);
			if (stored_crc != cacl_crc)
				log_mesg(0, 1, 1, fs_opt.debug, "%s: checksum for the bitmap block %llu is incorrect\n", __FILE__, bmap);
		}

		block = bit;
		offset = bit % bits_per_bmap;
		if(reiser4_bit_test(bmap_data + REISER4_BMAP_CHECKSUM_SIZE, offset)){
			bused++;
			pc_set_bit(block, bitmap, fs_info.totalblock);
			log_mesg(3, 0, 0, fs_opt.debug, "%s: bitmap is used %llu", __FILE__, block);
		} else {
			pc_clear_bit(block, bitmap, fs_info.totalblock);
			bfree++;
			log_mesg(3, 0, 0, fs_opt.debug, "%s: bitmap is free %llu", __FILE__, block);
		}
		/// update progress
		update_pui(&prog, bit, bit, 0);

	}

	if(bfree != le64toh(format40.free_blocks))
		log_mesg(0, 1, 1, fs_opt.debug, "%s: bitmap free count err, bfree:%llu, sfree=%llu\n", __FILE__, bfree, (unsigned long long)le64toh(format40.free_blocks));

	free(bmap_data);
	fs_close();
	/// update progress
	update_pui(&prog, 1, 1, 1);
}

void read_super_blocks(char* device, file_system_info* fs_info)
{

	if (fs_open(device) != 0) {
		return; // Abort
	}
	strncpy(fs_info->fs, reiser4_MAGIC, FS_MAGIC_SIZE);
	fs_info->block_size  = block_size;

	if (fs_info->block_size < MIN_REISER4_BLOCK_SIZE || fs_info->block_size > MAX_REISER4_BLOCK_SIZE || (fs_info->block_size & (fs_info->block_size - 1)) != 0) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Invalid block size detected in superblock: %lu.\n", fs_info->block_size);
		fs_close();
		return;
	}

	fs_info->totalblock  = le64toh(format40.block_count);

	if (fs_info->totalblock == 0 || fs_info->totalblock > MAX_REISER4_TOTAL_BLOCKS) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Maliciously large or zero total blocks detected in superblock: %llu. Max allowed: %llu\n", fs_info->totalblock, MAX_REISER4_TOTAL_BLOCKS);
		fs_close();
		return;
	}

	if (fs_info->block_size == 0 || fs_info->totalblock > ULLONG_MAX / fs_info->block_size) {
		log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Potential overflow or division by zero in device size calculation. totalblock: %llu, block_size: %lu\n",
			 fs_info->totalblock, fs_info->block_size);
		fs_close();
		return;
	}
	fs_info->device_size = fs_info->block_size * fs_info->totalblock;

	fs_info->usedblocks  = fs_info->totalblock - le64toh(format40.free_blocks);
	fs_info->superBlockUsedBlocks = fs_info->usedblocks;
	fs_close();
}
