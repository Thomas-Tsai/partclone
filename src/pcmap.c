/*
 * pcmap.c — read-only mapping of a partclone image onto a virtual
 * block device.  See pcmap.h.
 *
 * Header, bitmap and their checksums are parsed and validated by
 * partclone core (load_image_desc / load_image_bitmap); this file adds
 * the chunked prefix-sum ordinal index and the segmented read path
 * (TODO.md design pts 1-3, validated by the Phase 0 ublk prototype).
 * Bitmap words follow partclone core's bitmap.h layout (LSB-first,
 * PART_BITS_PER_LONG bits per word).
 */

#include <config.h>
#include <features.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

/* partclone.h and bitmap.h are pulled in by pcmap.h; the repo's core
 * headers carry no include guards, so include them exactly once. */
#include "pcmap.h"

int pc_pread_full(int fd, void *buf, size_t n, off_t off)
{
	uint8_t *p = buf;
	size_t done = 0;

	while (done < n) {
		ssize_t r = pread(fd, p + done, n - done, off + done);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			break;
		done += r;
	}

	return done;
}

/* number of used blocks in [0, b) */
static unsigned long long pc_used_before(const struct pc_map *m,
					 unsigned long long b)
{
	unsigned long long chunk = b / PC_MAP_CHUNK_BLOCKS;
	unsigned long long acc = m->used_before[chunk];
	unsigned long long w = chunk * (PC_MAP_CHUNK_BLOCKS / PART_BITS_PER_LONG);
	unsigned long long wlast = b / PART_BITS_PER_LONG;
	unsigned int rem = b % PART_BITS_PER_LONG;

	for (; w < wlast; w++)
		acc += __builtin_popcountl(m->bitmap[w]);

	if (rem)
		acc += __builtin_popcountl(m->bitmap[wlast] &
					   ((1UL << rem) - 1));

	return acc;
}

static int pc_build_index(struct pc_map *m)
{
	unsigned long long c, lo, hi, w, acc;

	m->nchunks = (m->totalblock + PC_MAP_CHUNK_BLOCKS - 1)
		     / PC_MAP_CHUNK_BLOCKS;
	m->used_before = calloc(m->nchunks + 1, sizeof(unsigned long long));
	if (!m->used_before)
		return -1;

	for (c = 1; c <= m->nchunks; c++) {
		lo = (c - 1) * PC_MAP_CHUNK_BLOCKS;
		hi = c * PC_MAP_CHUNK_BLOCKS;
		if (hi > m->totalblock)
			hi = m->totalblock;
		acc = 0;
		for (w = lo / PART_BITS_PER_LONG;
		     w < (hi + PART_BITS_PER_LONG - 1) / PART_BITS_PER_LONG;
		     w++) {
			unsigned long mask = ~0UL;

			if ((w + 1) * PART_BITS_PER_LONG > hi)
				mask = (1UL << (hi - w * PART_BITS_PER_LONG)) - 1;
			acc += __builtin_popcountl(m->bitmap[w] & mask);
		}
		m->used_before[c] = m->used_before[c - 1] + acc;
	}

	return 0;
}

int pc_map_open(struct pc_map *m, int fd, cmd_opt *opt)
{
	image_head img_head;
	struct stat st;
	unsigned long long used;

	memset(m, 0, sizeof(*m));
	m->fd = fd;

	if (fstat(fd, &st) == -1)
		log_mesg(0, 1, 1, opt->debug, "pcmap: fstat image failed: %s\n",
			 strerror(errno));
	if (!S_ISREG(st.st_mode))
		log_mesg(0, 1, 1, opt->debug, "pcmap: image is not a regular file\n");

	load_image_desc(&m->fd, opt, &img_head, &m->fs_info, &m->img_opt);

	m->bitmap = pc_alloc_bitmap(m->fs_info.totalblock);
	if (!m->bitmap)
		log_mesg(0, 1, 1, opt->debug, "pcmap: not enough memory for bitmap\n");

	load_image_bitmap(&m->fd, *opt, m->fs_info, m->img_opt, m->bitmap,
			  &img_head);

	m->data_offset = lseek(m->fd, 0, SEEK_CUR);
	if (m->data_offset == (off_t)-1)
		log_mesg(0, 1, 1, opt->debug, "pcmap: lseek image failed: %s\n",
			 strerror(errno));

	m->device_size = m->fs_info.device_size;
	m->totalblock = m->fs_info.totalblock;
	m->block_size = m->fs_info.block_size;
	m->blocks_per_checksum = m->img_opt.blocks_per_checksum;
	m->checksum_size = m->img_opt.checksum_size;

	if (!m->block_size || !m->totalblock || !m->device_size)
		log_mesg(0, 1, 1, opt->debug, "pcmap: invalid image header fields\n");
	if (m->blocks_per_checksum == 0 && m->checksum_size)
		log_mesg(0, 1, 1, opt->debug,
			 "pcmap: checksum_size set but blocks_per_checksum is 0\n");

	if (pc_build_index(m) == -1)
		log_mesg(0, 1, 1, opt->debug,
			 "pcmap: not enough memory for the ordinal index\n");

	used = m->used_before[m->nchunks];
	if (used != m->fs_info.usedblocks)
		log_mesg(1, 0, 0, opt->debug,
			 "pcmap: bitmap used blocks (%llu) != header usedblocks (%llu)\n",
			 used, m->fs_info.usedblocks);

	return 0;
}

/*
 * Serve one read: device [off, off+len) -> buf.  Zero-fills holes and
 * everything beyond the blocks area (e.g. the NTFS tail), clamps at
 * device_size (short read at EOF).
 */
ssize_t pc_map_read(struct pc_map *m, void *buf, size_t len,
		    unsigned long long off)
{
	uint8_t *p = buf;
	unsigned long long cur, end;

	if (off >= m->device_size)
		return 0;
	if (len > m->device_size - off)
		len = m->device_size - off;

	cur = off;
	end = off + len;

	while (cur < end) {
		unsigned long long b = cur / m->block_size;
		unsigned long long boff = cur % m->block_size;
		unsigned long long maxb, nbytes, nb = 0;
		int r;

		if (b >= m->totalblock) {
			memset(p, 0, end - cur);
			break;
		}

		maxb = (end - cur + boff + m->block_size - 1) / m->block_size;

		if (pc_test_bit(b, m->bitmap, m->totalblock)) {
			unsigned long long u = pc_used_before(m, b);
			unsigned long long stream = m->data_offset
				+ u * m->block_size
				+ (m->blocks_per_checksum
				   ? (u / m->blocks_per_checksum) * m->checksum_size
				   : 0);

			while (nb < maxb && b + nb < m->totalblock &&
			       pc_test_bit(b + nb, m->bitmap, m->totalblock))
				nb++;

			if (m->blocks_per_checksum) {
				unsigned long long to_bound =
					m->blocks_per_checksum -
					(u % m->blocks_per_checksum);

				if (nb > to_bound)
					nb = to_bound;
			}

			nbytes = nb * m->block_size - boff;
			if (nbytes > end - cur)
				nbytes = end - cur;

			r = pc_pread_full(m->fd, p, nbytes,
					  (off_t)(stream + boff));
			if (r < 0)
				return -EIO;
			if ((size_t)r < nbytes)
				memset(p + r, 0, nbytes - r);
		} else {
			while (nb < maxb && b + nb < m->totalblock &&
			       !pc_test_bit(b + nb, m->bitmap, m->totalblock))
				nb++;

			nbytes = nb * m->block_size - boff;
			if (nbytes > end - cur)
				nbytes = end - cur;

			memset(p, 0, nbytes);
		}

		p += nbytes;
		cur += nbytes;
	}

	return len;
}

void pc_map_close(struct pc_map *m)
{
	free(m->bitmap);
	free(m->used_before);
	memset(m, 0, sizeof(*m));
}
