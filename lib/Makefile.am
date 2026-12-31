## libpartclone -- core library and loadable filesystem backend modules

AUTOMAKE_OPTIONS = subdir-objects

AM_CPPFLAGS = \
	-D_FILE_OFFSET_BITS=64 \
	-DLOCALEDIR='"$(localedir)"' \
	-DPTC_PLUGIN_DIR='"$(plugindir)"' \
	-include $(srcdir)/ptc-compat.h \
	$(PCL_XXHASH_CFLAGS) $(ISAL_CFLAGS) $(NCURSES_CFLAGS)

AM_CFLAGS = -D_FILE_OFFSET_BITS=64
if ENABLE_MEMTRACE
AM_CFLAGS += -DMEMTRACE -DMEMWATCH -DMW_STDIO
endif

if ENABLE_XXHASH
PCL_XXHASH_LIBS = $(XXHASH_LIBS)
PCL_XXHASH_CFLAGS = $(XXHASH_CFLAGS)
else
PCL_XXHASH_LIBS =
PCL_XXHASH_CFLAGS =
endif

if ENABLE_TINFO
TINFO_LIBS = -ltinfo
else
TINFO_LIBS =
endif

if ENABLE_NCURSESW
NCURSES_CFLAGS = -I/usr/include/ncursesw
NCURSES_LIBS = -lncursesw
else
NCURSES_CFLAGS =
NCURSES_LIBS =
endif

if ENABLE_STATIC
BTRFS_STATIC_CFLAGS = -Dparse_range=btrfs_parse_range
else
BTRFS_STATIC_CFLAGS =
endif

if X64
BTRFS_ASM_SOURCE = btrfs/crypto/crc32c-pcl-intel-asm_64.S
else
BTRFS_ASM_SOURCE =
endif

if REISERFS_BACKEND_LIB
REISERFS_SOURCE = reiserfsclone_lib.c
REISERFS_LIBS = -lreiserfs -ldal
else
REISERFS_SOURCE = reiserfsclone_builtin.c
REISERFS_LIBS =
endif

if REISER4_BACKEND_LIB
REISER4_SOURCE = reiser4clone_lib.c
REISER4_LIBS = -lreiser4 -laal
else
REISER4_SOURCE = reiser4clone_builtin.c
REISER4_LIBS =
endif

if ENABLE_NTFS_3G
PTC_NTFS_CFLAGS = -DNTFS3G
PTC_NTFS_LIBS = -lntfs-3g
else
PTC_NTFS_CFLAGS = -DNTFS
PTC_NTFS_LIBS = -lntfs
endif

PLUGIN_LDFLAGS = -module -avoid-version

## ---------------------------------------------------------------------------
## Core library
## ---------------------------------------------------------------------------
lib_LTLIBRARIES = libpartclone.la
libpartclone_la_SOURCES = \
	partclone.c \
	progress.c \
	json_status.c \
	checksum.c \
	torrent_helper.c \
	engine.c \
	ptc-util.c \
	ptc-bitmap.c \
	ptc-reader.c \
	ptc-fs-backend.c \
	ptc-client.c \
	ptc-image.c \
	ptc-runtime.c

libpartclone_la_LDFLAGS = -version-info 0:0:0
libpartclone_la_LIBADD = \
	$(OPENSSL_LIBS) $(ZLIB_LIBS) $(ZSTD_LIBS) \
	$(PCL_XXHASH_LIBS) $(ISAL_LIBS) \
	$(BLKID_LIBS) $(LIBINTL) \
	$(TINFO_LIBS) $(NCURSES_LIBS) -ldl -lpthread

## ---------------------------------------------------------------------------
## Installed public headers
## ---------------------------------------------------------------------------
partclone_includedir = $(includedir)/partclone
partclone_include_HEADERS = \
	libpartclone.h \
	ptc-types.h \
	ptc-client.h \
	ptc-image.h \
	ptc-bitmap.h \
	ptc-reader.h

noinst_HEADERS = \
	partclone.h bitmap.h checksum.h progress.h fs_common.h \
	json_status.h torrent_helper.h engine.h \
	ptc-util.h ptc-bitmap-internal.h ptc-i18n.h \
	ptc-fs-backend.h ptc-runtime.h ptc-compat.h version.h

pkgconfigdir = $(libdir)/pkgconfig
pkgconfig_DATA = partclone.pc

## ---------------------------------------------------------------------------
## Filesystem backend plugins (installed into $(libdir)/partclone)
## ---------------------------------------------------------------------------
plugindir = $(libdir)/partclone
plugin_LTLIBRARIES = libpartclone_raw.la
libpartclone_raw_la_SOURCES = ddclone.c backend-module.c
libpartclone_raw_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=dd_read_super_blocks -Dread_bitmap=dd_read_bitmap -DPTC_MODULE_NAME='"raw"'  -DPTC_MODULE_MAGIC=raw_MAGIC -DPTC_MODULE_DESCRIPTION='"Raw / device to device (dd)"'  -DPTC_MODULE_READ_SUPER=dd_read_super_blocks -DPTC_MODULE_READ_BITMAP=dd_read_bitmap
libpartclone_raw_la_CFLAGS =
libpartclone_raw_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_raw_la_LIBADD = libpartclone.la
if ENABLE_EXTFS
plugin_LTLIBRARIES += libpartclone_extfs.la
libpartclone_extfs_la_SOURCES = extfsclone.c backend-module.c
libpartclone_extfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=extfs_read_super_blocks -Dread_bitmap=extfs_read_bitmap -DPTC_MODULE_NAME='"extfs"'  -DPTC_MODULE_MAGIC=extfs_MAGIC -DPTC_MODULE_DESCRIPTION='"ext2/ext3/ext4"'  -DPTC_MODULE_READ_SUPER=extfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=extfs_read_bitmap
libpartclone_extfs_la_CFLAGS =
libpartclone_extfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_extfs_la_LIBADD = libpartclone.la -lext2fs -lcom_err
endif
if ENABLE_REISERFS
plugin_LTLIBRARIES += libpartclone_reiserfs.la
libpartclone_reiserfs_la_SOURCES = $(REISERFS_SOURCE) backend-module.c
libpartclone_reiserfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=reiserfs_read_super_blocks -Dread_bitmap=reiserfs_read_bitmap -DPTC_MODULE_NAME='"reiserfs"'  -DPTC_MODULE_MAGIC=reiserfs_MAGIC -DPTC_MODULE_DESCRIPTION='"ReiserFS 3.6"'  -DPTC_MODULE_READ_SUPER=reiserfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=reiserfs_read_bitmap
libpartclone_reiserfs_la_CFLAGS =
libpartclone_reiserfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_reiserfs_la_LIBADD = libpartclone.la $(REISERFS_LIBS)
endif
if ENABLE_REISER4
plugin_LTLIBRARIES += libpartclone_reiser4.la
libpartclone_reiser4_la_SOURCES = $(REISER4_SOURCE) backend-module.c
libpartclone_reiser4_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=reiser4_read_super_blocks -Dread_bitmap=reiser4_read_bitmap -DPTC_MODULE_NAME='"reiser4"'  -DPTC_MODULE_MAGIC=reiser4_MAGIC -DPTC_MODULE_DESCRIPTION='"Reiser4"'  -DPTC_MODULE_READ_SUPER=reiser4_read_super_blocks -DPTC_MODULE_READ_BITMAP=reiser4_read_bitmap
libpartclone_reiser4_la_CFLAGS =
libpartclone_reiser4_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_reiser4_la_LIBADD = libpartclone.la $(REISER4_LIBS)
endif
if ENABLE_HFSP
plugin_LTLIBRARIES += libpartclone_hfsp.la
libpartclone_hfsp_la_SOURCES = hfsplusclone.c backend-module.c
libpartclone_hfsp_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=hfsp_read_super_blocks -Dread_bitmap=hfsp_read_bitmap -Dpost_clone_fixup=hfsp_post_clone_fixup -DPTC_MODULE_NAME='"hfsp"'  -DPTC_MODULE_MAGIC=hfsplus_MAGIC -DPTC_MODULE_DESCRIPTION='"HFS+"'  -DPTC_MODULE_READ_SUPER=hfsp_read_super_blocks -DPTC_MODULE_READ_BITMAP=hfsp_read_bitmap -DPTC_MODULE_POST_FIXUP=hfsp_post_clone_fixup
libpartclone_hfsp_la_CFLAGS =
libpartclone_hfsp_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_hfsp_la_LIBADD = libpartclone.la
endif
if ENABLE_APFS
plugin_LTLIBRARIES += libpartclone_apfs.la
libpartclone_apfs_la_SOURCES = apfsclone.c backend-module.c
libpartclone_apfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=apfs_read_super_blocks -Dread_bitmap=apfs_read_bitmap -DPTC_MODULE_NAME='"apfs"'  -DPTC_MODULE_MAGIC=apfs_MAGIC -DPTC_MODULE_DESCRIPTION='"APFS"'  -DPTC_MODULE_READ_SUPER=apfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=apfs_read_bitmap
libpartclone_apfs_la_CFLAGS =
libpartclone_apfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_apfs_la_LIBADD = libpartclone.la
endif
if ENABLE_FAT
plugin_LTLIBRARIES += libpartclone_fat.la
libpartclone_fat_la_SOURCES = fatclone.c backend-module.c
libpartclone_fat_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=fat_read_super_blocks -Dread_bitmap=fat_read_bitmap -DPTC_MODULE_NAME='"fat"'  -DPTC_MODULE_MAGIC=fat_MAGIC -DPTC_MODULE_DESCRIPTION='"FAT12/16/32"'  -DPTC_MODULE_READ_SUPER=fat_read_super_blocks -DPTC_MODULE_READ_BITMAP=fat_read_bitmap
libpartclone_fat_la_CFLAGS =
libpartclone_fat_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_fat_la_LIBADD = libpartclone.la
endif
if ENABLE_EXFAT
plugin_LTLIBRARIES += libpartclone_exfat.la
libpartclone_exfat_la_SOURCES = exfatclone.c exfat/cluster.c exfat/utf.c exfat/utils.c exfat/lookup.c exfat/io.c exfat/log.c exfat/node.c exfat/mount.c exfat/time.c backend-module.c
libpartclone_exfat_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=exfat_read_super_blocks -Dread_bitmap=exfat_read_bitmap -Dutf16_to_utf8=exfat_utf16_to_utf8 -Dutf8_to_utf16=exfat_utf8_to_utf16 -DPTC_MODULE_NAME='"exfat"'  -DPTC_MODULE_MAGIC=exfat_MAGIC -DPTC_MODULE_DESCRIPTION='"exFAT"'  -DPTC_MODULE_READ_SUPER=exfat_read_super_blocks -DPTC_MODULE_READ_BITMAP=exfat_read_bitmap
libpartclone_exfat_la_CFLAGS = -DEXFAT -D_GNU_SOURCE -std=c99
libpartclone_exfat_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_exfat_la_LIBADD = libpartclone.la
endif
if ENABLE_F2FS
plugin_LTLIBRARIES += libpartclone_f2fs.la
libpartclone_f2fs_la_SOURCES = f2fsclone.c f2fs/fsck.c f2fs/mount.c f2fs/mkquota.c f2fs/quotaio.c f2fs/dump.c f2fs/dir.c f2fs/quotaio_v2.c f2fs/node.c f2fs/segment.c f2fs/xattr.c f2fs/dict.c f2fs/quotaio_tree.c f2fs/libf2fs.c f2fs/libf2fs_io.c f2fs/libf2fs_zoned.c f2fs/nls_utf8.c backend-module.c
libpartclone_f2fs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=f2fs_read_super_blocks -Dread_bitmap=f2fs_read_bitmap -Dutf16_to_utf8=f2fs_utf16_to_utf8 -Dutf8_to_utf16=f2fs_utf8_to_utf16 -DPTC_MODULE_NAME='"f2fs"'  -DPTC_MODULE_MAGIC=f2fs_MAGIC -DPTC_MODULE_DESCRIPTION='"F2FS"'  -DPTC_MODULE_READ_SUPER=f2fs_read_super_blocks -DPTC_MODULE_READ_BITMAP=f2fs_read_bitmap
libpartclone_f2fs_la_CFLAGS = -DF2FS -DHAVE_MNTENT_H=1 -DHAVE_SYS_MOUNT_H=1 -DHAVE_SYS_SYSMACROS_H=1 -DHAVE_SYS_UTSNAME_H=1 -DHAVE_SCSI_SG_H=1 -DHAVE_SYS_IOCTL_H=1 -DHAVE_LINUX_HDREG_H -DHAVE_LINUX_LIMITS_H=1 -DHAVE_LINUX_TYPES_H=1 -DHAVE_LSEEK64=1 -DHAVE_SETMNTENT=1 -I$(srcdir)/f2fs
libpartclone_f2fs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_f2fs_la_LIBADD = libpartclone.la -luuid
endif
if ENABLE_NILFS2
plugin_LTLIBRARIES += libpartclone_nilfs2.la
libpartclone_nilfs2_la_SOURCES = nilfsclone.c backend-module.c
libpartclone_nilfs2_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=nilfs2_read_super_blocks -Dread_bitmap=nilfs2_read_bitmap -DPTC_MODULE_NAME='"nilfs2"'  -DPTC_MODULE_MAGIC=nilfs_MAGIC -DPTC_MODULE_DESCRIPTION='"NILFS2"'  -DPTC_MODULE_READ_SUPER=nilfs2_read_super_blocks -DPTC_MODULE_READ_BITMAP=nilfs2_read_bitmap
libpartclone_nilfs2_la_CFLAGS =
libpartclone_nilfs2_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_nilfs2_la_LIBADD = libpartclone.la -lnilfs
endif
if ENABLE_NTFS
plugin_LTLIBRARIES += libpartclone_ntfs.la
libpartclone_ntfs_la_SOURCES = ntfsclone-ng.c backend-module.c
libpartclone_ntfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=ntfs_read_super_blocks -Dread_bitmap=ntfs_read_bitmap -DPTC_MODULE_NAME='"ntfs"'  -DPTC_MODULE_MAGIC=ntfs_MAGIC -DPTC_MODULE_DESCRIPTION='"NTFS"'  -DPTC_MODULE_READ_SUPER=ntfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=ntfs_read_bitmap
libpartclone_ntfs_la_CFLAGS = $(PTC_NTFS_CFLAGS)
libpartclone_ntfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_ntfs_la_LIBADD = libpartclone.la $(PTC_NTFS_LIBS)
endif
if ENABLE_UFS
plugin_LTLIBRARIES += libpartclone_ufs.la
libpartclone_ufs_la_SOURCES = ufsclone.c backend-module.c
libpartclone_ufs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=ufs_read_super_blocks -Dread_bitmap=ufs_read_bitmap -DPTC_MODULE_NAME='"ufs"'  -DPTC_MODULE_MAGIC=ufs_MAGIC -DPTC_MODULE_DESCRIPTION='"UFS1/UFS2"'  -DPTC_MODULE_READ_SUPER=ufs_read_super_blocks -DPTC_MODULE_READ_BITMAP=ufs_read_bitmap
libpartclone_ufs_la_CFLAGS = -DUFS -D_GNU_SOURCE
libpartclone_ufs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_ufs_la_LIBADD = libpartclone.la -lufs -lbsd
endif
if ENABLE_VMFS
plugin_LTLIBRARIES += libpartclone_vmfs.la
libpartclone_vmfs_la_SOURCES = vmfsclone.c backend-module.c
libpartclone_vmfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=vmfs_read_super_blocks -Dread_bitmap=vmfs_read_bitmap -DPTC_MODULE_NAME='"vmfs"'  -DPTC_MODULE_MAGIC=vmfs_MAGIC -DPTC_MODULE_DESCRIPTION='"VMFS"'  -DPTC_MODULE_READ_SUPER=vmfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=vmfs_read_bitmap
libpartclone_vmfs_la_CFLAGS = -DVMFS -D_GNU_SOURCE $(UUID_CFLAGS)
libpartclone_vmfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_vmfs_la_LIBADD = libpartclone.la -lvmfs -luuid
endif
if ENABLE_VMFS
plugin_LTLIBRARIES += libpartclone_vmfs5.la
libpartclone_vmfs5_la_SOURCES = vmfs5clone.c backend-module.c
libpartclone_vmfs5_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=vmfs5_read_super_blocks -Dread_bitmap=vmfs5_read_bitmap -DPTC_MODULE_NAME='"vmfs5"'  -DPTC_MODULE_MAGIC=vmfs_MAGIC -DPTC_MODULE_DESCRIPTION='"VMFS5"'  -DPTC_MODULE_READ_SUPER=vmfs5_read_super_blocks -DPTC_MODULE_READ_BITMAP=vmfs5_read_bitmap
libpartclone_vmfs5_la_CFLAGS = -DVMFS -D_GNU_SOURCE $(UUID_CFLAGS)
libpartclone_vmfs5_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_vmfs5_la_LIBADD = libpartclone.la -lvmfs -luuid
endif
if ENABLE_JFS
plugin_LTLIBRARIES += libpartclone_jfs.la
libpartclone_jfs_la_SOURCES = jfsclone.c backend-module.c
libpartclone_jfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=jfs_read_super_blocks -Dread_bitmap=jfs_read_bitmap -DPTC_MODULE_NAME='"jfs"'  -DPTC_MODULE_MAGIC=jfs_MAGIC -DPTC_MODULE_DESCRIPTION='"JFS"'  -DPTC_MODULE_READ_SUPER=jfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=jfs_read_bitmap
libpartclone_jfs_la_CFLAGS = -DJFS
libpartclone_jfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_jfs_la_LIBADD = libpartclone.la -ljfs -luuid
endif
if ENABLE_BTRFS
plugin_LTLIBRARIES += libpartclone_btrfs.la
libpartclone_btrfs_la_SOURCES = btrfsclone.c \
	btrfs_static_fixes.c \
	btrfs/crypto/blake2b-ref.c \
	btrfs/crypto/crc32c.c \
	btrfs/crypto/hash.c \
	btrfs/crypto/sha224-256.c \
	btrfs/kernel-lib/list_sort.c \
	btrfs/kernel-lib/raid56.c \
	btrfs/kernel-lib/rbtree.c \
	btrfs/kernel-lib/tables.c \
	btrfs/kernel-shared/ulist.c \
	btrfs/kernel-shared/zoned.c \
	btrfs/kernel-shared/extent-tree.c \
	btrfs/kernel-shared/ctree.c \
	btrfs/kernel-shared/volumes.c \
	btrfs/kernel-shared/disk-io.c \
	btrfs/kernel-shared/delayed-ref.c \
	btrfs/kernel-shared/dir-item.c \
	btrfs/kernel-shared/extent_io.c \
	btrfs/kernel-shared/file-item.c \
	btrfs/kernel-shared/free-space-cache.c \
	btrfs/kernel-shared/free-space-tree.c \
	btrfs/kernel-shared/inode-item.c \
	btrfs/kernel-shared/print-tree.c \
	btrfs/kernel-shared/root-tree.c \
	btrfs/kernel-shared/transaction.c \
	btrfs/kernel-shared/uuid-tree.c \
	btrfs/kernel-shared/accessors.c \
	btrfs/kernel-shared/extent-io-tree.c \
	btrfs/kernel-shared/locking.c \
	btrfs/kernel-shared/messages.c \
	btrfs/kernel-shared/async-thread.c \
	btrfs/kernel-shared/tree-checker.c \
	btrfs/libbtrfsutil/stubs.c \
	btrfs/libbtrfsutil/subvolume.c \
	btrfs/libbtrfsutil/qgroup.c \
	btrfs/libbtrfs/send-stream.c \
	btrfs/common/device-scan.c \
	btrfs/common/messages.c \
	btrfs/common/path-utils.c \
	btrfs/common/rbtree-utils.c \
	btrfs/common/utils.c \
	btrfs/common/device-utils.c \
	btrfs/common/fsfeatures.c \
	btrfs/common/units.c \
	btrfs/common/open-utils.c \
	btrfs/common/parse-utils.c \
	btrfs/common/extent-cache.c \
	btrfs/common/string-utils.c \
	btrfs/common/filesystem-utils.c \
	btrfs/common/cpu-utils.c \
	btrfs/common/sysfs-utils.c \
	btrfs/common/reproducible.c \
	btrfs/check/repair.c \
	$(BTRFS_ASM_SOURCE) backend-module.c
libpartclone_btrfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=btrfs_read_super_blocks -Dread_bitmap=btrfs_read_bitmap -Dcrc32c_le=btrfs_crc32c_le -Dlist_sort=btrfs_list_sort -DPTC_MODULE_NAME='"btrfs"'  -DPTC_MODULE_MAGIC=btrfs_MAGIC -DPTC_MODULE_DESCRIPTION='"BTRFS"'  -DPTC_MODULE_READ_SUPER=btrfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=btrfs_read_bitmap
libpartclone_btrfs_la_CFLAGS = -std=gnu11 -DBTRFS -DBTRFS_FLAT_INCLUDES -D_XOPEN_SOURCE=700 -D_GNU_SOURCE -DCRYPTOPROVIDER_BUILTIN=1 -I$(srcdir)/btrfs -I$(srcdir)/btrfs/include -I$(srcdir)/btrfs/libbtrfsutil $(BTRFS_STATIC_CFLAGS)
libpartclone_btrfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_btrfs_la_LIBADD = libpartclone.la -luuid -lblkid $(OPENSSL_LIBS) $(ZLIB_LIBS) $(ZSTD_LIBS)
endif
if ENABLE_MINIX
plugin_LTLIBRARIES += libpartclone_minix.la
libpartclone_minix_la_SOURCES = minixclone.c backend-module.c
libpartclone_minix_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=minix_read_super_blocks -Dread_bitmap=minix_read_bitmap -DPTC_MODULE_NAME='"minix"'  -DPTC_MODULE_MAGIC=minix_MAGIC -DPTC_MODULE_DESCRIPTION='"MINIX"'  -DPTC_MODULE_READ_SUPER=minix_read_super_blocks -DPTC_MODULE_READ_BITMAP=minix_read_bitmap
libpartclone_minix_la_CFLAGS = -DMINIX
libpartclone_minix_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_minix_la_LIBADD = libpartclone.la
endif
if ENABLE_XFS
plugin_LTLIBRARIES += libpartclone_xfs.la
libpartclone_xfs_la_SOURCES = xfsclone.c xfs/libxfs/buf_mem.c xfs/libxfs/cache.c xfs/libxfs/defer_item.c xfs/libxfs/init.c xfs/libxfs/inode.c xfs/libxfs/iunlink.c xfs/libxfs/kmem.c xfs/libxfs/listxattr.c xfs/libxfs/logitem.c xfs/libxfs/rdwr.c xfs/libxfs/topology.c xfs/libxfs/trans.c xfs/libxfs/util.c xfs/libxfs/xfblob.c xfs/libxfs/xfile.c xfs/libxfs/xfs_ag.c xfs/libxfs/xfs_ag_resv.c xfs/libxfs/xfs_alloc.c xfs/libxfs/xfs_alloc_btree.c xfs/libxfs/xfs_attr.c xfs/libxfs/xfs_attr_leaf.c xfs/libxfs/xfs_attr_remote.c xfs/libxfs/xfs_bit.c xfs/libxfs/xfs_bmap.c xfs/libxfs/xfs_bmap_btree.c xfs/libxfs/xfs_btree.c xfs/libxfs/xfs_btree_mem.c xfs/libxfs/xfs_btree_staging.c xfs/libxfs/xfs_da_btree.c xfs/libxfs/xfs_defer.c xfs/libxfs/xfs_dir2.c xfs/libxfs/xfs_dir2_block.c xfs/libxfs/xfs_dir2_data.c xfs/libxfs/xfs_dir2_leaf.c xfs/libxfs/xfs_dir2_node.c xfs/libxfs/xfs_dir2_sf.c xfs/libxfs/xfs_dquot_buf.c xfs/libxfs/xfs_exchmaps.c xfs/libxfs/xfs_group.c xfs/libxfs/xfs_ialloc.c xfs/libxfs/xfs_ialloc_btree.c xfs/libxfs/xfs_iext_tree.c xfs/libxfs/xfs_inode_buf.c xfs/libxfs/xfs_inode_fork.c xfs/libxfs/xfs_inode_util.c xfs/libxfs/xfs_log_rlimit.c xfs/libxfs/xfs_metadir.c xfs/libxfs/xfs_metafile.c xfs/libxfs/xfs_parent.c xfs/libxfs/xfs_refcount.c xfs/libxfs/xfs_refcount_btree.c xfs/libxfs/xfs_rmap.c xfs/libxfs/xfs_rmap_btree.c xfs/libxfs/xfs_rtbitmap.c xfs/libxfs/xfs_rtgroup.c xfs/libxfs/xfs_sb.c xfs/libxfs/xfs_symlink_remote.c xfs/libxfs/xfs_trans_inode.c xfs/libxfs/xfs_trans_resv.c xfs/libxfs/xfs_trans_space.c xfs/libxfs/xfs_types.c xfs/libfrog/radix-tree.c xfs/libfrog/list_sort.c xfs/libfrog/crc32.c xfs/libfrog/linux.c xfs/libfrog/util.c xfs/libfrog/bitmap.c xfs/libfrog/avl64.c backend-module.c
libpartclone_xfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=xfs_read_super_blocks -Dread_bitmap=xfs_read_bitmap -Dcrc32c_le=xfs_crc32c_le -Dlist_sort=xfs_list_sort -DPTC_MODULE_NAME='"xfs"'  -DPTC_MODULE_MAGIC=xfs_MAGIC -DPTC_MODULE_DESCRIPTION='"XFS"'  -DPTC_MODULE_READ_SUPER=xfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=xfs_read_bitmap
libpartclone_xfs_la_CFLAGS = -I$(srcdir)/xfs/include -I$(srcdir)/xfs/libxfs/ -I$(srcdir)/xfs/include/xfs/ -I$(srcdir)/xfs/ -DXFS -D_GNU_SOURCE -DNDEBUG $(UUID_CFLAGS) $(URCU_CFLAGS)
libpartclone_xfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_xfs_la_LIBADD = libpartclone.la -lrt -luuid -lblkid $(URCU_LIBS)
endif
if ENABLE_ZFS
plugin_LTLIBRARIES += libpartclone_zfs.la
libpartclone_zfs_la_SOURCES = zfsclone.c zfs/zfs_nvlist.c zfs/zfs_compress.c zfs/zfs_spa.c zfs/zfs_dmu.c zfs/zfs_zap.c zfs/zfs_spacemap.c zfs/zfs_traverse.c backend-module.c
libpartclone_zfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=zfs_read_super_blocks -Dread_bitmap=zfs_read_bitmap -DPTC_MODULE_NAME='"zfs"'  -DPTC_MODULE_MAGIC=zfs_MAGIC -DPTC_MODULE_DESCRIPTION='"ZFS"'  -DPTC_MODULE_READ_SUPER=zfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=zfs_read_bitmap
libpartclone_zfs_la_CFLAGS = -DZFS -D_GNU_SOURCE -I$(srcdir)/zfs
libpartclone_zfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_zfs_la_LIBADD = libpartclone.la -llz4 -lz -lblkid -luuid
endif
if ENABLE_OPENZFS
plugin_LTLIBRARIES += libpartclone_openzfs.la
libpartclone_openzfs_la_SOURCES = openzfsclone.c backend-module.c
libpartclone_openzfs_la_CPPFLAGS = $(AM_CPPFLAGS) -Dread_super_blocks=openzfs_read_super_blocks -Dread_bitmap=openzfs_read_bitmap -DPTC_MODULE_NAME='"openzfs"'  -DPTC_MODULE_MAGIC=zfs_MAGIC -DPTC_MODULE_DESCRIPTION='"OpenZFS"'  -DPTC_MODULE_READ_SUPER=openzfs_read_super_blocks -DPTC_MODULE_READ_BITMAP=openzfs_read_bitmap
libpartclone_openzfs_la_CFLAGS = -DZFS -D_GNU_SOURCE -D_REENTRANT -D_LARGEFILE64_SOURCE -I/usr/include/libzfs -I/usr/include/libspl
libpartclone_openzfs_la_LDFLAGS = $(PLUGIN_LDFLAGS)
libpartclone_openzfs_la_LIBADD = libpartclone.la -lzpool -lzfs -lzfs_core -lnvpair -luutil -lblkid -luuid -ludev -lcrypto -lzstd -lz -ldl $(OPENSSL_LIBS) $(ZLIB_LIBS) $(ZSTD_LIBS)
endif

## ---------------------------------------------------------------------------
## Maintainer clean
## ---------------------------------------------------------------------------
EXTRA_DIST = partclone.pc.in

MAINTAINERCLEANFILES = Makefile.in
CLEANFILES =
