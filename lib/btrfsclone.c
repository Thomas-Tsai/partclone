/**
 * btrfsclone.c - part of Partclone project
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * read btrfs super block and extent
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <getopt.h>
#include <uuid/uuid.h>

#include "btrfs/kernel-shared/ctree.h"
#include "btrfs/kernel-shared/volumes.h"
#include "btrfs/kernel-shared/disk-io.h"
#include "btrfs/common/extent-cache.h"
#include "kernel-shared/tree-checker.h"
#include "btrfs/common/utils.h"
#include "btrfs/libbtrfs/version.h"


#include "partclone.h"
#include "btrfsclone.h"
#include "progress.h"
#include "ptc-runtime.h"
#include "fs_common.h"

struct btrfs_fs_info *info;
struct btrfs_root *root;
struct btrfs_path path = { 0 };
int block_size = 0;
uint64_t dev_size = 0;
static unsigned long long total_block = 0;

extern progress_bar prog;
static unsigned long long walk_items = 0;
static unsigned long long items_this_root = 0;
static unsigned long roots_total = 0;
static double est_total = 0;
static double est_done_sum = 0;
static double est_current = 0;
static int bitmap_phase = 0;
static volatile int bitmap_done = 0;

/* rough work estimate of a tree from its root node: nritems scaled by a
 * presumed fanout per level; only used for fuzzy progress weighting */
static double root_item_weight(struct extent_buffer *eb)
{
    double est = btrfs_header_nritems(eb);
    int level = btrfs_header_level(eb);

    while (level-- > 0)
	est *= 200;
    return est > 0 ? est : 1;
}

static void *thread_update_bitmap_pui(void *arg);

/// Cache of logical extents already pushed through check_extent_bitmap().
/// Snapshots re-enumerate the same shared extents once per snapshot, and the
/// extent tree walk enumerates every extent again on top of the fs trees, so
/// the same extent is mapped and marked many times over. Skipping fully
/// visited extents turns that O(snapshots x extents) rework into O(1)
/// lookups; marking is idempotent, so the final bitmap is unchanged.
///
/// The cache key is (type, bytenr, length): the "type" argument of
/// check_extent_bitmap() selects whether the length expanded by
/// btrfs_map_block() (to the rest of a single-profile chunk) is clamped
/// back to the request, so two calls with identical (bytenr, length) but
/// different type do NOT mark the same physical range. Keying only on
/// (bytenr, length) was observed to drop those extra marks: on a
/// single-device FS, a 16 MiB file extent visited first with type 1 then
/// skipped with type 0 lost the remaining 48 MiB of chunk marking.
static struct cache_tree visited_extents;

static int extent_visited(u64 bytenr, u64 len, int type)
{
	struct cache_extent *e;

	if (len == 0)
		return 1;
	/* lookup_cache_extent2() matches any overlap within the same objectid,
	 * not just containment (see cache_tree_comp_range2()); a partial
	 * overlap must NOT count as visited or the unvisited tail of the
	 * extent would be dropped from the bitmap. Only skip when an existing
	 * entry strictly contains the whole [bytenr, bytenr+len) range. */
	e = lookup_cache_extent2(&visited_extents, (u64)type, bytenr, len);
	if (!e)
		return 0;
	return e->start <= bytenr && bytenr + len <= e->start + e->size;
}

static void extent_mark_visited(u64 bytenr, u64 len, int type)
{
	struct cache_extent *pe;

	if (len == 0)
		return;
	pe = malloc(sizeof(*pe));
	if (!pe)
		return;
	pe->objectid = (u64)type;
	pe->start = bytenr;
	pe->size = len;
	/* insert fails on overlap with an entry of the same objectid
	 * (-EEXIST); the overlapping part was already marked, dropping the
	 * insert only means the unique tail may be re-processed later, which
	 * is safe. */
	if (insert_cache_extent2(&visited_extents, pe))
		free(pe);
}

static void visited_extents_free(struct cache_extent *pe)
{
	free(pe);
}

/// number of tree blocks that could not be read while building the bitmap;
/// any non-zero value means the resulting image would silently miss data,
/// so read_bitmap() aborts at the end instead of producing a corrupt image.
static unsigned long unreadable_tree_blocks = 0;

///set useb block
static void set_bitmap(unsigned long* bitmap, uint64_t pos, uint64_t length){
    uint64_t block;
    uint64_t pos_block;
    uint64_t block_end;

    log_mesg(3, 0, 0, fs_opt.debug, "%s: offset: %llu size: %llu block_size: %i\n", __FILE__,  pos, length, block_size);
    if (pos > dev_size) {
	log_mesg(1, 0, 0, fs_opt.debug, "%s: offset(%llu) larger than device size(%llu), skip it.\n", __FILE__,  pos, dev_size);
	return;
    } 
    if ((pos+length) > dev_size){
        length = dev_size-pos;
    }
    pos_block = pos/block_size;
    block_end = (pos+length)/block_size;
    if ((pos+length)%block_size > 0)
	block_end++;

    log_mesg(3, 0, 0, fs_opt.debug, "%s: block offset: %llu block count: %llu\n",__FILE__,  pos_block, block_end);

    for(block = pos_block; block < block_end; block++){
	log_mesg(3, 0, 0, fs_opt.debug, "%s: block %i is used\n",__FILE__,  block);
	pc_set_bit(block, bitmap, total_block);
    }
}


static int get_num_copies(struct btrfs_fs_info *fs_info, u64 logical, u64 len)
{
	struct btrfs_mapping_tree *map_tree = &fs_info->mapping_tree;
	struct cache_extent *ce;
	struct map_lookup *map;
	int ret;

	ce = search_cache_extent(&map_tree->cache_tree, logical);
	if (!ce) {
		log_mesg(1, 0, 0, fs_opt.debug, "No mapping for %llu-%llu\n",
			(unsigned long long)logical,
			(unsigned long long)logical+len);
		return 1;
	}
	if (ce->start > logical || ce->start + ce->size < logical) {
		log_mesg(1, 0, 0, fs_opt.debug, "Invalid mapping for %llu-%llu, got \"%llu-%llu\"\n",
			(unsigned long long)logical,
			(unsigned long long)logical+len,
			(unsigned long long)ce->start,
			(unsigned long long)ce->start + ce->size);
		return 1;
	}
	map = container_of(ce, struct map_lookup, ce);

	if (map->type & (BTRFS_BLOCK_GROUP_DUP | BTRFS_BLOCK_GROUP_RAID1_MASK))
		ret = map->num_stripes;
	else if (map->type & BTRFS_BLOCK_GROUP_RAID10)
		ret = map->sub_stripes;
	else if (map->type & BTRFS_BLOCK_GROUP_RAID5)
		ret = 2;
	else if (map->type & BTRFS_BLOCK_GROUP_RAID6)
		ret = 3;
	else
		ret = 1;
	return ret;
}

int check_extent_bitmap(unsigned long* bitmap, u64 bytenr, u64 *num_bytes, int type)
{
    struct btrfs_multi_bio *multi = NULL;
    int ret = 0;
    int mirror;
    int num_copies;
    u64 maxlen;


    log_mesg(3, 0, 0, fs_opt.debug, "%s: check_extent_bitmap bytenr %llu and size %llu\n", __FILE__, bytenr, *num_bytes);
    if (*num_bytes % root->fs_info->sectorsize)
	return -EINVAL;

    if (extent_visited(bytenr, *num_bytes, type)) {
	log_mesg(3, 0, 0, fs_opt.debug, "%s: skip already-marked extent bytenr %llu size %llu\n", __FILE__, bytenr, *num_bytes);
	return 0;
    }

    if (type == 1){
	maxlen = *num_bytes;
    }

    num_copies = get_num_copies(info, bytenr, *num_bytes);

    for (mirror = 1; mirror <= num_copies; mirror++) {
        u64 length = *num_bytes;
        ret = btrfs_map_block(info, READ, bytenr, &length,
                &multi, mirror, NULL);
        if (ret) {
            log_mesg(1, 0, 0, fs_opt.debug, "%s: Couldn't map the block %llu mirror %d\n", __FILE__, bytenr, mirror);
            continue;
        }

        log_mesg(3, 0, 0, fs_opt.debug, "%s: read data from %llu and size %llu\n", __FILE__, multi->stripes[0].physical, length);

        if (type == 1){
            length = maxlen;
        }

        set_bitmap(bitmap, multi->stripes[0].physical, length);
        free(multi);
        multi = NULL;
    }
    extent_mark_visited(bytenr, *num_bytes, type);
    return 0;
}

static void dump_file_extent_item(unsigned long* bitmap, struct extent_buffer *eb,
				   int slot,
				   struct btrfs_file_extent_item *fi)
{
	int extent_type;
	/* file extent disk_bytenr is a *logical* address; it must be mapped
	 * through the chunk tree to physical device offsets (and all mirrors)
	 * via check_extent_bitmap(). Marking the logical address directly is
	 * only correct when logical == physical, which is not guaranteed. */
	u64 len;

	/* Read the type first: inline extents have a variable, smaller header
	 * and their data can end exactly at the node boundary, so the fixed
	 * disk_* members must not be touched for them (the accessor bounds
	 * check warns on reads past the end of the node). */
	extent_type = btrfs_file_extent_type(eb, fi);
	if (extent_type == BTRFS_FILE_EXTENT_INLINE) {
	    return;
	}

	/* Regular/preallocated items have a fixed size; guard against
	 * truncated items so member reads never cross the node boundary. */
	if (btrfs_item_size(eb, slot) < sizeof(struct btrfs_file_extent_item))
	    return;

	len = (u64)btrfs_file_extent_disk_num_bytes(eb, fi);

	if (extent_type == BTRFS_FILE_EXTENT_PREALLOC) {
		log_mesg(3, 0, 0, fs_opt.debug, "%s: DUMP: prealloc data disk byte %llu nr %llu\n", __FILE__,
		  (unsigned long long)btrfs_file_extent_disk_bytenr(eb, fi),
		  (unsigned long long)btrfs_file_extent_disk_num_bytes(eb, fi));
		check_extent_bitmap(bitmap, (u64)btrfs_file_extent_disk_bytenr(eb, fi), &len, 0);
		return;
	}
	log_mesg(3, 0, 0, fs_opt.debug, "DUMP: extent data disk byte %llu nr %llu\n",
		(unsigned long long)btrfs_file_extent_disk_bytenr(eb, fi),
		(unsigned long long)btrfs_file_extent_disk_num_bytes(eb, fi));
	check_extent_bitmap(bitmap, (u64)btrfs_file_extent_disk_bytenr(eb, fi), &len, 0);
}

int csum_bitmap(unsigned long* bitmap, struct btrfs_root *root){
    struct extent_buffer *leaf;
    struct btrfs_key key;
    u64 offset = 0, num_bytes = 0;
    u16 csum_size = btrfs_super_csum_size(root->fs_info->super_copy);
    int ret = 0;
    u64 data_len;
    unsigned long leaf_offset;

    log_mesg(2, 0, 0, fs_opt.debug, "%s: csum_bitmap\n", __FILE__);
    //root = root->fs_info->_csum_root;
    root = btrfs_csum_root(root->fs_info, 0);

    key.objectid = BTRFS_EXTENT_CSUM_OBJECTID;
    key.type = BTRFS_EXTENT_CSUM_KEY;
    key.offset = 0;

    ret = btrfs_search_slot(NULL, root, &key, &path, 0, 0);
    if (ret < 0) {
	log_mesg(0, 0, 1, fs_opt.debug, "%s: Error searching csum tree %d\n", __FILE__, ret);
	btrfs_free_path(&path);
	return ret;
    }

    if (ret > 0 && path.slots[0])
	path.slots[0]--;
    ret = 0;

    while (1) {
	if (path.slots[0] >= btrfs_header_nritems(path.nodes[0])) {
	    ret = btrfs_next_leaf(root, &path);
	    if (ret < 0) {
		log_mesg(0, 0, 1, fs_opt.debug, "%s: Error going to next leaf %d\n", __FILE__, ret);
		break;
	    }
	    if (ret)
		break;
	}
	leaf = path.nodes[0];

	btrfs_item_key_to_cpu(leaf, &key, path.slots[0]);
	if (key.type != BTRFS_EXTENT_CSUM_KEY) {
	    path.slots[0]++;
	    continue;
	}

	data_len = (btrfs_item_size(leaf, path.slots[0]) /
		csum_size) * root->fs_info->sectorsize;
	leaf_offset = btrfs_item_ptr_offset(leaf, path.slots[0]);
	log_mesg(2, 0, 0, fs_opt.debug, "%s: leaf_offset %lu\n", __FILE__, leaf_offset);
	log_mesg(2, 0, 0, fs_opt.debug, "%s: key.offset %lu\n", __FILE__, key.offset);
	ret = check_extent_bitmap(bitmap, key.offset, &data_len, 0);
	if (ret)
	    break;
	if (!num_bytes) {
	    offset = key.offset;
	} else if (key.offset != offset + num_bytes) {

	    offset = key.offset;
	    num_bytes = 0;
	}
	num_bytes += data_len;
	path.slots[0]++;
    }

    btrfs_release_path(&path);

    return ret;

}


void dump_start_leaf(unsigned long* bitmap, struct btrfs_root *root, struct extent_buffer *eb, int follow){

	u64 bytenr;
	/* size must always be initialized to nodesize: it is used to mark
	 * this node and its children below. Leaving it uninitialized marks
	 * nodes with an indeterminate length, which is mostly rejected by
	 * check_extent_bitmap(), so interior nodes of multi-level trees are
	 * silently dropped from the bitmap. */
	u64 size = (u64)root->fs_info->nodesize;
	u64 objectid;
	u64 offset;
	u32 type;
	int i;
	struct btrfs_disk_key disk_key;
	struct btrfs_file_extent_item *fi;


	if (!eb)
	return;
    walk_items++;
    items_this_root++;
    u32 nr = btrfs_header_nritems(eb);

    if (nr > ((root->fs_info->nodesize - sizeof(struct btrfs_header)) / sizeof(struct btrfs_item))) {
        log_mesg(0, 0, 1, fs_opt.debug, "Invalid number of items in btrfs node %llu, nritems: %d\n",
            (unsigned long long)btrfs_header_bytenr(eb), nr);
        return;
    }

    if (btrfs_is_leaf(eb)) {
	size = (u64)root->fs_info->nodesize;
	log_mesg(3, 0, 0, fs_opt.debug, "%s: DUMP: leaf %llu\n", __FILE__, (unsigned long long)btrfs_header_bytenr(eb));
	bytenr = (unsigned long long)btrfs_header_bytenr(eb);
	check_extent_bitmap(bitmap, bytenr, &size, 0);
	for (i = 0 ; i < nr ; i++) {
	    walk_items++;
	    items_this_root++;
	    btrfs_item_key(eb, &disk_key, i);
	    type = btrfs_disk_key_type(&disk_key);
	    if (type == BTRFS_EXTENT_DATA_KEY){
		fi = btrfs_item_ptr(eb, i,
			struct btrfs_file_extent_item);
		dump_file_extent_item(bitmap, eb, i, fi);
	    }
	    if (type == BTRFS_EXTENT_ITEM_KEY || type == BTRFS_METADATA_ITEM_KEY){
		objectid = btrfs_disk_key_objectid(&disk_key);
		offset = btrfs_disk_key_offset(&disk_key);
		log_mesg(3, 0, 0, fs_opt.debug, "%s: type == EXTENT/METADATA_ITEM_KEY(%u) %llu %llu\n", __FILE__, type, objectid, offset);
		check_extent_bitmap(bitmap, objectid, &offset, 1);
	    }

	}
	return;
    }

/*
    for (i = 0; i < nr; i++) {
	u64 blocknr = btrfs_node_blockptr(eb, i);
	btrfs_node_key(eb, &disk_key, i);
	btrfs_disk_key_to_cpu(&key, &disk_key);
	//printf("\t");
	//btrfs_print_key(&disk_key);
	//printf(" block %llu (%llu) gen %llu\n",
	//(unsigned long long)blocknr,
	//(unsigned long long)blocknr / size,
	//(unsigned long long)btrfs_node_ptr_generation(eb, i));
	//fflush(stdout);
    }
*/


    if (!follow)
	return;
    log_mesg(3, 0, 0, fs_opt.debug, "%s: follow %i\n", __FILE__, follow);
    for (i = 0; i < nr; i++) {
	log_mesg(3, 0, 0, fs_opt.debug, "%s: follow %i\n", __FILE__, follow);
	bytenr = (unsigned long long)btrfs_header_bytenr(eb);
	check_extent_bitmap(bitmap, bytenr, &size, 0);
        struct btrfs_tree_parent_check check = {
            .owner_root = btrfs_header_owner(eb),
            .transid = btrfs_node_ptr_generation(eb, i),
            .level = btrfs_header_level(eb),
        };
	struct extent_buffer *next = read_tree_block(root->fs_info,
		btrfs_node_blockptr(eb, i),  &check);
	if (IS_ERR_OR_NULL(next)) {
	    /* read_tree_block() returns ERR_PTR() on failure; dereferencing
	     * it crashes. Mark the child address from the parent pointer so
	     * the block itself is not dropped, and count the loss loudly:
	     * the child's subtree cannot be walked, so the bitmap is
	     * incomplete. */
	    unreadable_tree_blocks++;
	    log_mesg(0, 0, 1, fs_opt.debug, "%s: failed to read tree block %llu in tree %llu\n", __FILE__,
		    (unsigned long long)btrfs_node_blockptr(eb, i),
		    (unsigned long long)btrfs_header_owner(eb));
	    check_extent_bitmap(bitmap, btrfs_node_blockptr(eb, i), &size, 0);
	    continue;
	}
	bytenr = (unsigned long long)btrfs_header_bytenr(next);
	check_extent_bitmap(bitmap, bytenr, &size, 0);
	if (!extent_buffer_uptodate(next)) {
	    unreadable_tree_blocks++;
	    log_mesg(0, 0, 1, fs_opt.debug, "%s: failed to read %llu in tree %llu\n", __FILE__,
		    (unsigned long long)btrfs_node_blockptr(eb, i),
		    (unsigned long long)btrfs_header_owner(eb));
	    free_extent_buffer(next);
	    continue;
	}
	if (btrfs_is_leaf(next) && btrfs_header_level(eb) != 1)
	    log_mesg(0, 0, 1, fs_opt.debug, "%s(%i): BUG\n", __FILE__, __LINE__);
	if (btrfs_header_level(next) !=	btrfs_header_level(eb) - 1)
	    log_mesg(0, 0, 1, fs_opt.debug, "%s(%i): BUG\n", __FILE__, __LINE__);

	dump_start_leaf(bitmap, root, next, 1);
	free_extent_buffer(next);
    }


}



/// open device
static void fs_open(char* device){

    struct cache_tree root_cache;
    //struct btrfs_fs_info *info;
    u64 bytenr = 0;

    log_mesg(0, 0, 0, fs_opt.debug, "\n%s: btrfs library version = %s\n", __FILE__, BTRFS_BUILD_VERSION);

    cache_tree_init(&root_cache);
    struct open_ctree_args oca = { 0 };

    oca.filename = device;
    oca.sb_bytenr = bytenr;
    oca.root_tree_bytenr = 0;
    oca.chunk_tree_bytenr = 0;
    oca.flags = OPEN_CTREE_PARTIAL;
    info = open_ctree_fs_info(&oca);

    if (!info) {
	log_mesg(0, 1, 1, fs_opt.debug, "%s: Couldn't open file system\n", __FILE__);
    }
    root = info->fs_root;

    if (!extent_buffer_uptodate(info->tree_root->node) ||
	    !extent_buffer_uptodate(info->dev_root->node) ||
	    !extent_buffer_uptodate(info->chunk_root->node)) {
	log_mesg(0, 1, 1, fs_opt.debug, "%s: Critical roots corrupted, unable to fsck the FS\n", __FILE__);
    }


    if(!root){
	log_mesg(0, 1, 1, fs_opt.debug, "%s: Unable to open %s\n", __FILE__, device);	
    }

}

/// close device
static void fs_close(){
    close_ctree(root);
}

void read_bitmap(char* device, file_system_info fs_info, unsigned long* bitmap, int pui)
{

    int ret;
    struct btrfs_root *tree_root_scan;
    struct btrfs_key key;
    struct btrfs_disk_key disk_key;
    struct btrfs_key found_key;
    struct extent_buffer *leaf;
    struct btrfs_root_item ri;
    struct btrfs_root *csum_root;
    struct btrfs_root *extent_root;
    int slot;
    int bres;
    pthread_t prog_bitmap_thread;

    total_block = fs_info.totalblock;
    cache_tree_init(&visited_extents);

    /// init progress; the tree walk total is unknown, so a background
    /// thread maps structural phases, pre-scanned root count and a
    /// per-root item counter onto a 0..10000 (0.01%) scale
    progress_init(&prog, 0, 10000, 10000, BITMAP, 1);
    walk_items = 0;
    items_this_root = 0;
    roots_total = 0;
    est_total = 0;
    est_done_sum = 0;
    est_current = 0;
    bitmap_phase = 0;
    bitmap_done = 0;
    unreadable_tree_blocks = 0;
    bres = pthread_create(&prog_bitmap_thread, NULL, thread_update_bitmap_pui, NULL);
    if (bres) {
	log_mesg(0, 1, 1, fs_opt.debug, "%s, %i, thread create error\n", __func__, __LINE__);
    } else {
	ptc_runtime_track_thread(prog_bitmap_thread, &bitmap_done);
    }

    fs_open(device);
    dev_size = fs_info.device_size;
    block_size  = btrfs_super_nodesize(info->super_copy);
    u64 bsize = (u64)block_size;
    u64 sb_mirror_offset = 0;
    int sb_mirror = 0;

    set_bitmap(bitmap, 0, BTRFS_SUPER_INFO_OFFSET); // some data like mbr maybe in
    set_bitmap(bitmap, BTRFS_SUPER_INFO_OFFSET, block_size);
    for (sb_mirror = 0; sb_mirror <= BTRFS_SUPER_MIRROR_MAX; sb_mirror++){
        sb_mirror_offset = btrfs_sb_offset(sb_mirror);
        log_mesg(1, 0, 0, fs_opt.debug, "%s: sb mirror %i: %X\n", __FILE__, sb_mirror, sb_mirror_offset);
        set_bitmap(bitmap, sb_mirror_offset, block_size);
    } 

    csum_root = btrfs_csum_root(info, 0);
    extent_root = btrfs_extent_root(info, 0);
    check_extent_bitmap(bitmap, btrfs_root_bytenr(&extent_root->root_item), &bsize, 0);
    check_extent_bitmap(bitmap, btrfs_root_bytenr(&csum_root->root_item), &bsize, 0);
    //check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->quota_root->root_item), &block_size);
    check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->dev_root->root_item), &bsize, 0);
    //check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->tree_root->root_item), &block_size);
    /* chunk_root address lives in the superblock, not as a ROOT_ITEM in the
     * root tree, so chunk_root->root_item.bytenr is 0. Read it from the
     * superblock directly to guarantee the chunk root node is always marked
     * used even if the recursive dump_start_leaf() walk below is skipped
     * (e.g. when info->chunk_root->node is NULL) or fails. */
    check_extent_bitmap(bitmap, btrfs_super_chunk_root(info->super_copy), &bsize, 0);
    check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->fs_root->root_item), &bsize, 0);

    /* Root Tree: its address lives in the superblock (btrfs_super_root),
     * not as a ROOT_ITEM in the root tree itself, so
     * info->tree_root->root_item.bytenr is 0. Read it from the superblock
     * directly to guarantee the root tree node is always marked used even
     * if the recursive dump_start_leaf() walk below is skipped (e.g. when
     * info->tree_root->node is NULL) or fails. */
    check_extent_bitmap(bitmap, btrfs_super_root(info->super_copy), &bsize, 0);

    /* Quota Tree: optional, may be NULL when quotas are disabled. Only the
     * ROOT_ITEM_KEY scan below covers it otherwise; mark it explicitly so
     * a failing read_tree_block() cannot silently drop quota metadata. */
    if (info->quota_root)
	check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->quota_root->root_item), &bsize, 0);

    /* UUID Tree: optional, may be NULL. Same rationale as quota_root. */
    if (info->uuid_root)
	check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->uuid_root->root_item), &bsize, 0);

    /* Raid Stripe Tree: feature-gated (BTRFS_FEATURE_INCOMPAT_RAID_STRIPE_TREE),
     * may be NULL when the feature is not enabled. */
    if (btrfs_fs_incompat(info, RAID_STRIPE_TREE) && info->stripe_root)
	check_extent_bitmap(bitmap, btrfs_root_bytenr(&info->stripe_root->root_item), &bsize, 0);

    if (btrfs_fs_compat_ro(info, BLOCK_GROUP_TREE)) {
        struct btrfs_root *bg_root = btrfs_block_group_root(info);
        if (bg_root)
            check_extent_bitmap(bitmap, btrfs_root_bytenr(&bg_root->root_item), &bsize, 0);
    }

    //log_mesg(3, 0, 0, fs_opt.debug, "%s: super tree done.\n", __FILE__);

    bitmap_phase = 1;
    if (info->tree_root->node) {
	log_mesg(3, 0, 0, fs_opt.debug, "%s: root tree:\n", __FILE__);
	dump_start_leaf(bitmap, info->tree_root, info->tree_root->node, 1);
    }
    bitmap_phase = 2;
    if (info->chunk_root->node) {
	log_mesg(3, 0, 0, fs_opt.debug, "%s: chunk tree:\n", __FILE__);
	dump_start_leaf(bitmap, info->chunk_root, info->chunk_root->node, 1);
    }
    bitmap_phase = 3;
    tree_root_scan = info->tree_root;

    if (!extent_buffer_uptodate(tree_root_scan->node))
	goto no_node;

    key.offset = 0;
    key.objectid = 0;
    key.type = BTRFS_ROOT_ITEM_KEY;
    /* pre-scan: count ROOT_ITEMs and estimate each tree's item count
     * from its root node so phase-3 progress can weight the heavy trees
     * (extent/fs/csum) far above tiny ones (dev/quota/uuid); the root
     * tree is small and only one extra node per tree is read here */
    {
	struct btrfs_path cpath = { 0 };

	ret = btrfs_search_slot(NULL, tree_root_scan, &key, &cpath, 0, 0);
	while (1) {
	    leaf = cpath.nodes[0];
	    slot = cpath.slots[0];
	    if (slot >= btrfs_header_nritems(leaf)) {
		ret = btrfs_next_leaf(tree_root_scan, &cpath);
		if (ret != 0)
		    break;
		leaf = cpath.nodes[0];
		slot = cpath.slots[0];
	    }
	    btrfs_item_key(leaf, &disk_key, cpath.slots[0]);
	    btrfs_disk_key_to_cpu(&found_key, &disk_key);
	    if (found_key.type == BTRFS_ROOT_ITEM_KEY) {
		struct extent_buffer *rbuf;
		struct btrfs_tree_parent_check rcheck = { 0 };
		unsigned long roff;

		roff = btrfs_item_ptr_offset(leaf, cpath.slots[0]);
		read_extent_buffer(leaf, &ri, roff, sizeof(ri));
		rbuf = read_tree_block(tree_root_scan->fs_info, btrfs_root_bytenr(&ri), &rcheck);
		if (!IS_ERR_OR_NULL(rbuf)) {
		    if (extent_buffer_uptodate(rbuf))
			est_total += root_item_weight(rbuf);
		    free_extent_buffer(rbuf);
		}
		roots_total++;
	    }
	    cpath.slots[0]++;
	}
	btrfs_release_path(&cpath);
	if (est_total <= 0)
	    est_total = roots_total > 0 ? roots_total : 1;
    }
    ret = btrfs_search_slot(NULL, tree_root_scan, &key, &path, 0, 0);
    while(1) {
	leaf = path.nodes[0];
	slot = path.slots[0];
	if (slot >= btrfs_header_nritems(leaf)) {
	    ret = btrfs_next_leaf(tree_root_scan, &path);
	    if (ret != 0)
		break;
	    leaf = path.nodes[0];
	    slot = path.slots[0];
	}
	btrfs_item_key(leaf, &disk_key, path.slots[0]);
	btrfs_disk_key_to_cpu(&found_key, &disk_key);
	if (found_key.type == BTRFS_ROOT_ITEM_KEY) {
	    unsigned long offset;
	    struct extent_buffer *buf;
            struct btrfs_tree_parent_check check = { 0 };

	    items_this_root = 0;
	    est_current = 1;
	    offset = btrfs_item_ptr_offset(leaf, slot);
	    read_extent_buffer(leaf, &ri, offset, sizeof(ri));
	    buf = read_tree_block(tree_root_scan->fs_info, btrfs_root_bytenr(&ri), &check);
	    if (IS_ERR_OR_NULL(buf)) {
		/* see the note in dump_start_leaf(): read_tree_block() may
		 * return ERR_PTR(); skipping silently would drop this whole
		 * tree from the bitmap. Its address is still marked below via
		 * the extent tree walk, but its contents are not. */
		unreadable_tree_blocks++;
		log_mesg(0, 0, 1, fs_opt.debug, "%s: failed to read root tree block %llu (objectid %llu)\n", __FILE__,
			(unsigned long long)btrfs_root_bytenr(&ri),
			(unsigned long long)found_key.objectid);
		goto next;
	    }
	    if (!extent_buffer_uptodate(buf)) {
		unreadable_tree_blocks++;
		log_mesg(0, 0, 1, fs_opt.debug, "%s: root tree block %llu (objectid %llu) is not uptodate\n", __FILE__,
			(unsigned long long)btrfs_root_bytenr(&ri),
			(unsigned long long)found_key.objectid);
		free_extent_buffer(buf);
		goto next;
	    }
	    est_current = root_item_weight(buf);
	    dump_start_leaf(bitmap, tree_root_scan, buf, 1);
	    free_extent_buffer(buf);
	    est_done_sum += items_this_root > est_current ? items_this_root : est_current;
	}
next:
	path.slots[0]++;
    }
no_node:
    //csum_bitmap(bitmap, root);
    btrfs_release_path(&path);
    bitmap_done = 1;
    pthread_join(prog_bitmap_thread, NULL);
    ptc_runtime_untrack_thread(prog_bitmap_thread);
    cache_tree_free_extents(&visited_extents, visited_extents_free);
    update_pui(&prog, 1, 1, 1);
    log_mesg(1, 0, 0, fs_opt.debug, "%s: bitmap roots = %lu, est items = %.0f, walked items = %llu\n", __FILE__, roots_total, est_total, walk_items);
    if (unreadable_tree_blocks)
	log_mesg(0, 1, 1, fs_opt.debug, "%s: %lu tree block(s) could not be read; the bitmap would be incomplete, aborting instead of creating a corrupt image\n", __FILE__, unreadable_tree_blocks);
}

void read_super_blocks(char* device, file_system_info* fs_info)
{    
    fs_open(device);

    strncpy(fs_info->fs, btrfs_MAGIC, FS_MAGIC_SIZE);

    fs_info->block_size  = btrfs_super_nodesize(root->fs_info->super_copy);
    fs_info->usedblocks  = btrfs_super_bytes_used(root->fs_info->super_copy) / fs_info->block_size;
    fs_info->superBlockUsedBlocks = fs_info->usedblocks;
    fs_info->device_size = btrfs_super_total_bytes(root->fs_info->super_copy);
    fs_info->totalblock  = fs_info->device_size / fs_info->block_size;
    log_mesg(0, 0, 0, fs_opt.debug, "block_size = %i\n", fs_info->block_size);
    log_mesg(0, 0, 0, fs_opt.debug, "usedblock = %lli\n", fs_info->usedblocks);
    log_mesg(0, 0, 0, fs_opt.debug, "superBlockUsedBlocks = %lli\n", fs_info->superBlockUsedBlocks);
    log_mesg(0, 0, 0, fs_opt.debug, "device_size = %llu\n", fs_info->device_size);
    log_mesg(0, 0, 0, fs_opt.debug, "totalblock = %lli\n", fs_info->totalblock);

    fs_close();
    log_mesg(0, 0, 0, fs_opt.debug, "%s: fs_close\n", __FILE__);
}

static void *thread_update_bitmap_pui(void *arg){

    static const unsigned long long stage_floor[] = { 1 * 100, 5 * 100, 10 * 100, 15 * 100 };
    unsigned long long display;

    while (bitmap_done == 0) {
	if (bitmap_phase < 3) {
	    display = stage_floor[bitmap_phase];
	} else {
	    double cur = (double)items_this_root;
	    double frac;
	    if (cur > est_current)
		cur = est_current;
	    frac = (est_done_sum + cur) / est_total;
	    if (frac > 1.0)
		frac = 1.0;
	    display = 15 * 100 + (unsigned long long)(frac * 85 * 100);
	}
	update_pui(&prog, display, display, 0);
	ptc_runtime_wait_stop(&bitmap_done, 2);
    }
    return NULL;
}

