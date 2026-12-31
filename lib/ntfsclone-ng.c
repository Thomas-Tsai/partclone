/**
 * ntfsclone.c - part of Partclone project
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * read ntfs super block and bitmap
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
#include <inttypes.h>
#include <malloc.h>
#include <stdarg.h>
#include <getopt.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <linux/types.h>
#include <errno.h>

#define NTFS_DO_NOT_CHECK_ENDIANS
#define NTFS_MAX_CLUSTER_SIZE   65536

#ifdef NTFS3G
#include <ntfs-3g/device.h>
#include <ntfs-3g/volume.h>
#include <ntfs-3g/bitmap.h>
#include <ntfs-3g/misc.h>
#include <ntfs-3g/bootsect.h>
#else
#include <ntfs/device.h>
#include <ntfs/volume.h>
#include <ntfs/bitmap.h>
#include <ntfs/support.h>
#endif

#include <assert.h>

#include "partclone.h"
#include "ntfsclone-ng.h"
#include "progress.h"
#include "fs_common.h"

#define MAX_NTFS_CLUSTERS (8ULL * 1024 * 1024 * 1024) // Max clusters (approx 32TB @ 4KB/cluster) to prevent DoS from maliciously large cluster count

/// define mount flag
#ifdef NTFS_MNT_RDONLY
#define LIBNTFS_VER_10 1
#else
#define NTFS_MNT_RDONLY 1
#define LIBNTFS_VER_9 1
#endif

ntfs_volume *ntfs;

#ifdef NTFS3G
/**
 * Read-only fallback to the backup NTFS boot sector (issue #150).
 *
 * When the primary boot sector is damaged, libntfs-3g refuses to mount
 * the volume and offers no mount flag to make it use the backup copy kept
 * in the last 512 bytes of the volume. Work around this by mounting
 * through a custom ntfs_device that serves the backup boot sector for
 * reads covering the first sector. The source device is never written.
 */
#define NTFS_BS_SIZE 512

static unsigned char ntfs_backup_bs[NTFS_BS_SIZE];
static int ntfs_backup_bs_active = 0;
static struct ntfs_device_operations ntfs_bs_redirect_ops;

static int ntfs_boot_sector_is_valid(const unsigned char* bs)
{
    return ntfs_boot_sector_is_ntfs((NTFS_BOOT_SECTOR*)bs);
}

/**
 * ntfs_load_backup_boot_sector - read the backup boot sector stored in the
 * last 512 bytes of the device and check it describes an NTFS volume.
 */
static int ntfs_load_backup_boot_sector(const char* device)
{
    int fd;
    off_t device_size;

    fd = open(device, O_RDONLY);
    if (fd < 0)
        return 0;
    device_size = lseek(fd, 0, SEEK_END);
    if (device_size >= (off_t)NTFS_BS_SIZE
            && pread(fd, ntfs_backup_bs, NTFS_BS_SIZE, device_size - NTFS_BS_SIZE) == NTFS_BS_SIZE
            && ntfs_boot_sector_is_valid(ntfs_backup_bs)) {
        close(fd);
        return 1;
    }
    close(fd);
    return 0;
}

/**
 * Serve the bytes of the first sector from the backup boot sector; every
 * other read goes to the real device untouched.
 */
static s64 ntfs_bs_redirect_read(struct ntfs_device *dev, void *buf, s64 count)
{
    s64 pos, n, r;

    if (!ntfs_backup_bs_active || count <= 0)
        return ntfs_device_default_io_ops.read(dev, buf, count);

    pos = ntfs_device_default_io_ops.seek(dev, 0, SEEK_CUR);
    if (pos < 0 || pos >= NTFS_BS_SIZE)
        return ntfs_device_default_io_ops.read(dev, buf, count);

    n = (count < NTFS_BS_SIZE - pos) ? count : NTFS_BS_SIZE - pos;
    memcpy(buf, ntfs_backup_bs + pos, n);
    if (ntfs_device_default_io_ops.seek(dev, n, SEEK_CUR) < 0)
        return -1;
    if (n == count)
        return n;
    r = ntfs_device_default_io_ops.read(dev, (char*)buf + n, count - n);
    return (r < 0) ? n : n + r;
}

static s64 ntfs_bs_redirect_pread(struct ntfs_device *dev, void *buf, s64 count, s64 offset)
{
    s64 n, r;

    if (!ntfs_backup_bs_active || count <= 0 || offset < 0 || offset >= NTFS_BS_SIZE)
        return ntfs_device_default_io_ops.pread(dev, buf, count, offset);

    n = (count < NTFS_BS_SIZE - offset) ? count : NTFS_BS_SIZE - offset;
    memcpy(buf, ntfs_backup_bs + offset, n);
    if (n == count)
        return n;
    r = ntfs_device_default_io_ops.pread(dev, (char*)buf + n, count - n, offset + n);
    return (r < 0) ? n : n + r;
}

/**
 * ntfs_mount_check_backup - mount @device read-only, falling back to the
 * backup boot sector when the primary one is damaged and --use-backup-boot
 * was requested. On failure NULL is returned (with errno set) and the
 * device, if allocated, has been freed.
 */
static ntfs_volume* ntfs_mount_check_backup(const char* device)
{
    unsigned char primary_bs[NTFS_BS_SIZE];
    struct ntfs_device *dev;
    ntfs_volume *vol;
    int fd, primary_ok = 0, err;

    if (!fs_opt.use_backup_boot)
        return ntfs_mount(device, NTFS_MNT_RDONLY);

    fd = open(device, O_RDONLY);
    if (fd >= 0) {
        primary_ok = (pread(fd, primary_bs, NTFS_BS_SIZE, 0) == NTFS_BS_SIZE)
            && ntfs_boot_sector_is_valid(primary_bs);
        close(fd);
    }
    if (primary_ok)
        return ntfs_mount(device, NTFS_MNT_RDONLY);

    log_mesg(1, 0, 0, fs_opt.debug, "%s: primary boot sector is damaged, trying the backup boot sector\n", __FILE__);
    if (!ntfs_load_backup_boot_sector(device)) {
        log_mesg(1, 0, 0, fs_opt.debug, "%s: backup boot sector is damaged too\n", __FILE__);
        /* let libntfs-3g report the original mount error */
        return ntfs_mount(device, NTFS_MNT_RDONLY);
    }

    ntfs_backup_bs_active = 1;
    ntfs_bs_redirect_ops = ntfs_device_default_io_ops;
    ntfs_bs_redirect_ops.read = ntfs_bs_redirect_read;
    ntfs_bs_redirect_ops.pread = ntfs_bs_redirect_pread;

    dev = ntfs_device_alloc(device, 0, &ntfs_bs_redirect_ops, NULL);
    if (!dev)
        return ntfs_mount(device, NTFS_MNT_RDONLY);
    vol = ntfs_device_mount(dev, NTFS_MNT_RDONLY);
    if (!vol) {
        err = errno;
        ntfs_device_free(dev);
        errno = err;
        return NULL;
    }
    log_mesg(1, 0, 0, fs_opt.debug, "%s: using the backup boot sector\n", __FILE__);
    return vol;
}
#endif /* NTFS3G */


/********************************************************
 * Routines for counting attributes free bits.
 *
 * Used to count and verify number of free clusters
 * as per ntfs volume $BitMap.
 *
 * Copied from ntfs-3g 2009.11.14 source code:
 *
 ********************************************************/

/* Below macros are 32-bit ready. */
#define BCX(x) ((x) - (((x) >> 1) & 0x77777777) - \
                      (((x) >> 2) & 0x33333333) - \
                      (((x) >> 3) & 0x11111111))

#define BITCOUNT(x) (((BCX(x) + (BCX(x) >> 4)) & 0x0F0F0F0F) % 255)

#ifndef NTFS3G
static u8 *ntfs_init_lut256(void)
{
        int i;
        u8 *lut;

        lut = (u8 *)ntfs_malloc(256);
        if (lut)
                for(i = 0; i < 256; i++)
                        *(lut + i) = 8 - BITCOUNT(i);
        return lut;
}

static s64 ntfs_attr_get_free_bits(ntfs_attr *na)
{
        u8 *buf, *lut;
        s64 br      = 0;
        s64 total   = 0;
        s64 nr_free = 0;

        lut = ntfs_init_lut256();
        if (!lut)
                return -1;

        buf = ntfs_malloc(65536);
        if (!buf)
                goto out;

        while (1) {
                u32 *p;
                br = ntfs_attr_pread(na, total, 65536, buf);
                if (br <= 0)
                        break;
                total += br;
                p = (u32 *)buf + br / 4 - 1;
                for (; (u8 *)p >= buf; p--) {
                        nr_free += lut[ *p        & 255] +
                                   lut[(*p >>  8) & 255] +
                                   lut[(*p >> 16) & 255] +
                                   lut[(*p >> 24)      ];
                }
                switch (br % 4) {
                        case 3:  nr_free += lut[*(buf + br - 3)];
                        case 2:  nr_free += lut[*(buf + br - 2)];
                        case 1:  nr_free += lut[*(buf + br - 1)];
                }
        }
        free(buf);
out:
        free(lut);
        if (!total || br < 0)
                return -1;
        return nr_free;
}

/* End of ntfs-3g routines code copy */
/*********************************************************/
#endif

/// open device
static void fs_open(char* device){

    int	    err;
    unsigned long long device_size, volume_size;
    extern cmd_opt opt;

#ifdef NTFS3G
    ntfs = ntfs_mount_check_backup(device);
#else
    if (fs_opt.use_backup_boot)
        log_mesg(0, 0, 1, fs_opt.debug, "%s: --use-backup-boot is not supported by this ntfs library\n", __FILE__);
    ntfs = ntfs_mount(device, NTFS_MNT_RDONLY);
#endif
    if (!ntfs) {
        err = errno;
        log_mesg(0, 1, 1, fs_opt.debug, "%s: NOT NTFS partition, ntfs mount error %i\n", __FILE__, err);
        /* A failed mount leaves no usable volume. Without this exit,
         * --force would turn the fatal message above into a warning and
         * read_bitmap()/read_super_blocks() would dereference the NULL
         * ntfs pointer. */
        close_ncurses();
        fprintf(stderr, "Partclone fail, please check %s !\n", opt.logfile);
        exit(1);
    } else {
        
        if(fs_opt.ignore_fschk){
            log_mesg(1, 0, 0, fs_opt.debug, "%s: Ignore filesystem check\n", __FILE__);
        }else{
            if (ntfs->flags & VOLUME_IS_DIRTY) {
                log_mesg(0, 1, 1, fs_opt.debug, "%s: NTFS Volume '%s' is scheduled for a check or it was shutdown\nuncleanly. Please boot Windows or fix it by fsck.\n", __FILE__, device);
            } else {
                log_mesg(3, 0, 0, fs_opt.debug, "%s: NTFS Volume '%s' is clean\n", __FILE__, device);
            }
        }

        if (NTFS_MAX_CLUSTER_SIZE < ntfs->cluster_size) {
            log_mesg(0, 1, 1, fs_opt.debug, "%s: NTFS Cluster size %"PRIu32" is too large!\n", __FILE__, ntfs->cluster_size);
        } else {
            log_mesg(3, 0, 0, fs_opt.debug, "%s: NTFS Cluster size is right!\n", __FILE__);
        }

        log_mesg(3, 0, 0, fs_opt.debug, "%s: NTFS volume version: %d.%d\n", __FILE__, ntfs->major_ver, ntfs->minor_ver);

        if (!ntfs_version_is_supported(ntfs)) {
            log_mesg(3, 0, 0, fs_opt.debug, "%s: libntfs open/mount %s as ntfs successfull\n", __FILE__, device);
        } else {
            log_mesg(0, 1, 1, fs_opt.debug, "%s: Unknown NTFS version\n", __FILE__);
        }

        // Initialize free clusters metric
#ifdef NTFS3G
        ntfs->free_clusters = ntfs_attr_get_free_bits(ntfs->lcnbmp_na);

        if ( ntfs->free_clusters < 0 || ntfs->free_clusters >= ntfs->nr_clusters) {
            log_mesg(0, 1, 1, fs_opt.debug, "%s: Bad number of free (%"PRId64") or total (%"PRId64") clusters!\n", __FILE__,
                ntfs->free_clusters, ntfs->nr_clusters); 
        }

#else
        ntfs->nr_free_clusters = ntfs_attr_get_free_bits(ntfs->lcnbmp_na);

        if ( ntfs->nr_free_clusters < 0 || ntfs->nr_free_clusters >= ntfs->nr_clusters) {
            log_mesg(0, 1, 1, fs_opt.debug, "%s: Bad number of free (%ld) or total (%"PRId64") clusters!\n", __FILE__,
                ntfs->nr_free_clusters, ntfs->nr_clusters); 
        }

#endif
        device_size = ntfs_device_size_get(ntfs->dev, 1);
        volume_size = ntfs->nr_clusters * ntfs->cluster_size;

        log_mesg(3, 0, 0, fs_opt.debug, "%s: Cluster size\t: %"PRIu32"\n", __FILE__, ntfs->cluster_size);
        log_mesg(3, 0, 0, fs_opt.debug, "%s: Volume size\t: %"PRIu32" * %"PRId64" + 512 = %llu + 512 = %llu\n", __FILE__, 
                ntfs->cluster_size,
                ntfs->nr_clusters,
                volume_size,
                (volume_size+512)
                );
        log_mesg(3, 0, 0, fs_opt.debug, "%s: Device size\t: %llu\n", __FILE__, device_size);

        if (device_size < volume_size) {
            log_mesg(0, 1, 1, fs_opt.debug, "%s: Current NTFS volume size is bigger than the device size (%llu)!\nCorrupt partition table or incorrect device partitioning?\n", __FILE__, device_size);
        }

    }


}

/// close device
static void fs_close(){
    int ret = ntfs_umount(ntfs, 0);

    if (ret != 0) {
        log_mesg(0, 0, 1, fs_opt.debug, "%s: NTFS unmount error %i!\n", __FILE__, errno);
    }
}

void read_bitmap(char* device, file_system_info fs_info, unsigned long* bitmap, int pui)
{
    unsigned char	*ntfs_bitmap;
    unsigned long long	current_block, used_block, free_block, pos;
    long long int	count;
    unsigned long	bitmap_size;
    int start = 0;
    int bit_size = 1;

    fs_open(device);
    bitmap_size = (ntfs->nr_clusters + 7) / 8;

    if (bitmap_size > ntfs->lcnbmp_na->data_size) {
        log_mesg(0, 1, 1, fs_opt.debug, "%s: calculated bitmap size (%lu) > lcnbmp_na->data_size (%"PRId64")\n", __FILE__, bitmap_size, ntfs->lcnbmp_na->data_size);
    }
 
    ntfs_bitmap = (unsigned char*)malloc(bitmap_size);
    //ntfs_bitmap = (unsigned char*)calloc(sizeof(unsigned char), bitmap_size);

    if ((bitmap == NULL) || (ntfs_bitmap == NULL)) {
        log_mesg(0, 1, 1, fs_opt.debug, "%s: bitmap alloc error\n", __FILE__);
    }
    assert(ntfs_bitmap != NULL);
    memset(ntfs_bitmap, 0, bitmap_size);

    pos = 0;
    used_block = 0;
    free_block = 0;
    count = ntfs_attr_pread(ntfs->lcnbmp_na, pos, bitmap_size, ntfs_bitmap);

    /// init progress
    progress_bar   prog;
    progress_init(&prog, start, fs_info.totalblock, fs_info.totalblock, BITMAP, bit_size);

    if (count == -1){					    // On error and nothing has been read
	log_mesg(0, 1, 1, fs_opt.debug, "%s: read ntfs attr error: %s\n", __FILE__, strerror(errno));
    }
    if (count != bitmap_size){
	log_mesg(0, 1, 1, fs_opt.debug, "%s: the readed size of ntfs_attr not expected: %s\n", __FILE__, strerror(errno));
    }

    for (current_block = 0; current_block < ntfs->nr_clusters; current_block++)
    {
        char bit;
        bit = ntfs_bit_get(ntfs_bitmap, current_block);
        if (bit == -1){                                     // Return -1 on error
	    log_mesg(0, 1, 1, fs_opt.debug, "%s: check bitmap error\n", __FILE__); 
	}else if(bit == 1){				    // The value of the bit (0 or 1)
            pc_set_bit(current_block, bitmap, fs_info.totalblock);
            used_block++;
        } else {
            pc_clear_bit(current_block, bitmap, fs_info.totalblock);
            free_block++;
        }
        /// update progress
        update_pui(&prog, current_block, current_block, 0);

    }

    // Mark all blocks between the end of the NTFS cluster grid and the end of
    // the device as used: they hold the copy of the Boot Record located after
    // the end of the NTFS volume (see read_super_blocks).
    for (current_block = ntfs->nr_clusters; current_block < fs_info.totalblock; current_block++) {
        pc_set_bit(current_block, bitmap, fs_info.totalblock);
        used_block++;
    }

    /// update progress
    update_pui(&prog, 1, 1, 1);

    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Used Block\t: %llu\n", __FILE__, used_block);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Free Block\t: %llu\n", __FILE__, free_block);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Calculated Bitmap Size\t: %lu\n", __FILE__, bitmap_size);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Bitmap attribute data size\t: %"PRId64"\n", __FILE__, ntfs->lcnbmp_na->data_size);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Bitmap attribute initialized size\t: %"PRId64"\n", __FILE__, ntfs->lcnbmp_na->initialized_size);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: [bitmap] Bitmap attribute allocated size\t: %"PRId64"\n", __FILE__, ntfs->lcnbmp_na->allocated_size);

    free(ntfs_bitmap);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: bitmap alloc free\n", __FILE__);
    fs_close();
    log_mesg(3, 0, 0, fs_opt.debug, "%s: fs_close done\n", __FILE__);

    if (used_block != fs_info.usedblocks) {
        log_mesg(0, 1, 1, fs_opt.debug, "%s: used blocks count mismatch: %llu in header, %llu from read_bitmap\n", __FILE__,
            fs_info.usedblocks, used_block);
    }

}

void read_super_blocks(char* device, file_system_info* fs_info)
{
    fs_open(device);
    strncpy(fs_info->fs, ntfs_MAGIC, FS_MAGIC_SIZE);
    fs_info->block_size  = ntfs->cluster_size;

    if (ntfs->nr_clusters < 0 || (unsigned long long)ntfs->nr_clusters > MAX_NTFS_CLUSTERS) {
        log_mesg(0, 1, 1, fs_opt.debug, "ERROR: Maliciously large or negative nr_clusters detected: %"PRId64". Max allowed: %llu\n",
                 ntfs->nr_clusters, MAX_NTFS_CLUSTERS);
        fs_close();
        return;
    }
    fs_info->totalblock  = ntfs->nr_clusters;
#ifdef NTFS3G
    log_mesg(3, 0, 0, fs_opt.debug, "%s: ntfs - nr_free:\t: %"PRId64"\n", __FILE__, ntfs->free_clusters);
    fs_info->usedblocks  = ntfs->nr_clusters - ntfs->free_clusters;
#else
    log_mesg(3, 0, 0, fs_opt.debug, "%s: ntfs - nr_free:\t: %ld\n", __FILE__, ntfs->nr_free_clusters);
    fs_info->usedblocks  = ntfs->nr_clusters - ntfs->nr_free_clusters;
#endif
    fs_info->device_size = ntfs_device_size_get(ntfs->dev, 1);
    fs_close();

    if (fs_info->device_size > (fs_info->totalblock * fs_info->block_size)) {

        // There is a copy of the Boot Record after the end of the NTFS volume.
        // See http://thestarman.pcministry.com/asm/mbr/NTFSBR.htm#BSback
        // Account for every block holding device space past the cluster grid;
        // the last one may be only partially present on the device.
        unsigned long long tail = fs_info->device_size - fs_info->totalblock * fs_info->block_size;
        unsigned long long extra = (tail + fs_info->block_size - 1) / fs_info->block_size;
        fs_info->totalblock += extra;
        fs_info->usedblocks += extra;
    }

    log_mesg(3, 0, 0, fs_opt.debug, "%s: hdr - usedblocks:\t: %llu\n", __FILE__, fs_info->usedblocks);
    log_mesg(3, 0, 0, fs_opt.debug, "%s: hdr - totalblocks:\t: %llu\n", __FILE__, fs_info->totalblock);
}

