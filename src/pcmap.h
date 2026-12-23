/*
 * pcmap.h — read-only mapping of a partclone image file onto a virtual
 * block device.  Phase 1 of the image-mount rework (TODO.md design
 * pts 1-3); the mapping core was validated byte-identical against
 * partclone.restore by the Phase 0 ublk prototype
 * (image-mount-PHASE0_RESULTS.md).
 *
 * pc_map_open() reuses partclone core's load_image_desc /
 * load_image_bitmap for header/bitmap parsing and validation, then
 * builds a chunked prefix-sum index over the bitmap.  pc_map_read()
 * serves arbitrary byte ranges of the virtual device: holes are
 * zero-filled, used runs are pread from the image stream, segmented at
 * checksum boundaries, clamped at device_size.
 *
 * The process must define partclone core's global `cmd_opt opt` and
 * have the log open (open_log) before calling pc_map_open — the core
 * loaders log through log_mesg().
 */
#ifndef PCMAP_H
#define PCMAP_H

#include <sys/types.h>

#include "partclone.h"

/* Blocks per prefix-sum chunk: ordinal(b) = used_before[b / CHUNK] +
 * popcount of bitmap words from the chunk start to b. */
#define PC_MAP_CHUNK_BLOCKS 4096ULL

struct pc_map {
	int fd;
	unsigned long long device_size;
	unsigned long long totalblock;
	unsigned int block_size;
	off_t data_offset;
	unsigned long blocks_per_checksum;
	unsigned int checksum_size;
	unsigned long long nchunks;
	unsigned long long *used_before;
	unsigned long *bitmap;
	file_system_info fs_info;
	image_options img_opt;
};

/* Parse and validate the image on fd (which must be a regular file
 * positioned at offset 0), load the bitmap, build the index.  The fd
 * stays owned by the caller.  Fatal image errors exit via log_mesg,
 * like the rest of partclone.  Returns 0. */
int pc_map_open(struct pc_map *m, int fd, cmd_opt *opt);

/* Serve [off, off+len) of the virtual device into buf.  Returns the
 * number of bytes served (short at device_size, 0 past it) or -EIO. */
ssize_t pc_map_read(struct pc_map *m, void *buf, size_t len,
		    unsigned long long off);

/* Release the index and bitmap (not the fd). */
void pc_map_close(struct pc_map *m);

/* pread that handles partial reads; returns bytes read (short at EOF)
 * or -1 with errno. */
int pc_pread_full(int fd, void *buf, size_t n, off_t off);

#endif
