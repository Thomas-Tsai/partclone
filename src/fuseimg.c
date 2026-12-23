/**
* The part of partclone
*
* Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
*
* The utility to print out the Image information.
*
* This program is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 2 of the License, or
* (at your option) any later version.
*/

#include <config.h>
#include <features.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <malloc.h>
#include <stdarg.h>
#include <string.h>

#define FUSE_USE_VERSION 31
#include <fuse3/fuse.h>
#include <errno.h>

/* pcmap.h pulls in partclone.h (and bitmap.h via it); the repo's core
 * headers carry no include guards, so include them exactly once. */
#include "pcmap.h"
off_t baseseek=0;
cmd_opt opt;
image_options    img_opt;
int dfr;                  /// file descriptor for source and target
unsigned long   *bitmap;  /// the point for bitmap data
file_system_info fs_info;
char *image_file;
static struct pc_map g_map;

void info_usage(void)
{
    fprintf(stderr, "partclone v%s http://partclone.org\n"
		    "Usage: partclone.fuseimg [FILE] [mount point]\n"
		    "\n"
		    , VERSION);
    exit(1);
}
unsigned long pathtoblock(const char *path)
{
    char bb[256];
    unsigned long block = 0;
    int sl = strlen(path);
    strncpy(bb, path+1, sl);
    bb[sl] = '\0';
    //block = atoi(bb);
    block = strtoul(bb, NULL, 16);
    block = block / fs_info.block_size;

    //printf("path = %s bb = %s block = %i\n", path, bb, block);
    return block;

}

size_t get_file_size(unsigned long block)
{
    unsigned long copied = 0;
    unsigned long long block_id = 0;
    for (block_id = block; block_id < fs_info.totalblock; block_id++) {
        if (pc_test_bit(block_id, bitmap, fs_info.totalblock)) {
            copied++;
        } else {
            break;
        }
    }
    return (size_t)(copied * fs_info.block_size);
}


/*
 * The legacy per-run (bittorrent) view: one pseudo-file per used run,
 * named by the run's byte offset in hex.  Reads are served by the
 * shared mapping core (pcmap.c) — the prefix-sum ordinal replaces the
 * old O(totalblock) per-block scan and per-block preads.
 */
size_t read_blocks_data(unsigned long block, char *buf, size_t size, off_t offset)
{
    ssize_t r = pc_map_read(&g_map, buf, size,
			    (unsigned long long)block * g_map.block_size
			    + (unsigned long long)offset);

    return r < 0 ? 0 : (size_t)r;
}

void info_options (void)
{
    memset(&opt, 0, sizeof(cmd_opt));
    opt.debug = 0;
    opt.quiet = 0;
    opt.info  = 1;
    opt.logfile = "/var/log/partclone.log";
    opt.target  = 0;
    opt.clone   = 0;
    opt.restore = 0;
    opt.info = 1;
    opt.source = image_file;
}



static int getattr_block(const char *path, struct stat *stbuf,
                         struct fuse_file_info *fi)
{
    (void) fi;
    unsigned long block = 0;
    memset(stbuf, 0, sizeof(struct stat));

    if (strcmp(path, "/") == 0) {
	stbuf->st_mode = S_IFDIR | 0755;
	stbuf->st_nlink = 2;
	return 0;
    }

    stbuf->st_mode = S_IFREG | 0644;
    stbuf->st_nlink = 1;
    block = pathtoblock(path);
    stbuf->st_size = get_file_size(block);
    return 0;

    //return -ENOENT;
}

static int readdir_block(const char *path, void *buf, fuse_fill_dir_t filler,
                         off_t offset, struct fuse_file_info *fi,
                         enum fuse_readdir_flags flags)
{
    (void) offset;
    (void) fi;
    (void) flags;
    char buffer[64];
    int n = 0;
    unsigned long long test_block = 0;

    filler(buf, ".", NULL, 0, 0);
    filler(buf, "..", NULL, 0, 0);

    for (test_block = 0; test_block < fs_info.totalblock; ++test_block){
	if (pc_test_bit(test_block, bitmap, fs_info.totalblock)){
	    n = sprintf (buffer, "%032llx", test_block*fs_info.block_size);
	    if (n >0){ 
		filler(buf, buffer, NULL, 0, 0);
		test_block = test_block + (get_file_size(test_block)/fs_info.block_size);
	    }
	}
    }

    return 0;
}

static int open_block(const char *path, struct fuse_file_info *fi)
{
    //image_head_v2    img_head;
    //memset(&opt, 0, sizeof(cmd_opt));
    //info_options();
    ////open_log(opt.logfile);

    //dfr = open(opt.source, O_RDONLY);
    //load_image_desc(&dfr, &opt, &img_head, &fs_info, &img_opt);
    //bitmap = pc_alloc_bitmap(fs_info.totalblock);
    //load_image_bitmap(&dfr, opt, fs_info, img_opt, bitmap, &img_head);
    //baseseek = lseek(dfr, 0, SEEK_CUR);
    fi->fh = dfr;
    return 0;
}

static int read_block(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{

    unsigned long block = 0;
    size_t r_size = 0;
    size_t len = 0;

    block = pathtoblock(path);
    len = get_file_size(block);

    if (path) {
	if (offset >= len) {
	    return 0;
	}

	if (offset + size > len) {
	    //printf("ReadIng Offset(%zd) size(%zu) > len(%zu)\n", offset, size, len);
	    r_size = read_blocks_data(block, buf, len-offset, offset);
	    return len - offset;
	}

	//printf("Read Offset(%zd) size(%zu) len(%zu)\n", offset, size, len);
	r_size = read_blocks_data(block, buf, size, offset);
	//printf("Read Size %zu\n", r_size);
	return r_size;

    }

    return -ENOENT;
}

int main(int argc, char *argv[])
{
    struct fuse_operations ptl_fuse_operations;

    if (argc < 2) {
        info_usage(); // Never returns.
    }
    image_file = realpath(argv[argc-2], NULL);
    argv[argc-2] = argv[argc-1];
    argv[argc-1] = NULL;
    argc--;

    memset(&ptl_fuse_operations, 0, sizeof(struct fuse_operations));
    ptl_fuse_operations.getattr = getattr_block;
    ptl_fuse_operations.open = open_block;
    ptl_fuse_operations.read = read_block;
    ptl_fuse_operations.readdir = readdir_block;

    memset(&opt, 0, sizeof(cmd_opt));
    info_options();
    open_log(opt.logfile);

    /**
    * open Image file
    */
    dfr = open(opt.source, O_RDONLY);
    if (dfr == -1){
	log_mesg(0, 1, 1, opt.debug, "fuseimg: Can't open file(%s)\n", opt.source);
    }

    /// parse and validate the image, load the bitmap and build the
    /// used-block ordinal index (mapping core shared with
    /// partclone.ublkimg)
    pc_map_open(&g_map, dfr, &opt);
    bitmap = g_map.bitmap;
    baseseek = g_map.data_offset;
    fs_info = g_map.fs_info;
    img_opt = g_map.img_opt;

    return fuse_main(argc, argv, &ptl_fuse_operations, NULL);
}
