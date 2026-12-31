## partclone command line front ends
##
## The clone/restore engine and all filesystem backends live in the shared
## library built in ../lib.  Every installed program here is a thin front end
## that selects a mode/backend from its argv[0] and delegates to libpartclone.

AUTOMAKE_OPTIONS = subdir-objects
AM_CPPFLAGS = -DLOCALEDIR=\"$(localedir)\" -D_FILE_OFFSET_BITS=64 -I$(top_srcdir)/lib
LDADD = $(LIBINTL)

sbin_PROGRAMS = \
	partclone.info \
	partclone.dd \
	partclone.restore \
	partclone.chkimg \
	partclone.imager \
	partclone.ntfsfixboot

TOOLBOX = srcdir=$(top_srcdir) builddir=$(top_builddir) $(top_srcdir)/toolbox

CRYPTO_DEPS = $(OPENSSL_LIBS) $(ZLIB_LIBS) $(ZSTD_LIBS)

if ENABLE_STATIC
AM_LDFLAGS = -all-static
LDADD_static = -ldl
else
LDADD_static =
endif

AM_CFLAGS = -D_FILE_OFFSET_BITS=64
if ENABLE_MEMTRACE
AM_CFLAGS += -DMEMTRACE -DMEMWATCH -DMW_STDIO
endif
if ENABLE_NCURSESW
AM_CFLAGS += -I/usr/include/ncursesw
endif

PTC_CLI_LDADD = $(top_builddir)/lib/libpartclone.la

partclone_info_SOURCES = info.c
partclone_info_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)

partclone_dd_SOURCES = main.c
partclone_dd_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
partclone_restore_SOURCES = main.c
partclone_restore_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
partclone_chkimg_SOURCES = main.c
partclone_chkimg_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
partclone_imager_SOURCES = main.c
partclone_imager_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)

partclone_ntfsfixboot_SOURCES = ntfsfixboot.c

if ENABLE_EXTFS
sbin_PROGRAMS += partclone.extfs
partclone_extfs_SOURCES = main.c
partclone_extfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_REISERFS
sbin_PROGRAMS += partclone.reiserfs
partclone_reiserfs_SOURCES = main.c
partclone_reiserfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_REISER4
sbin_PROGRAMS += partclone.reiser4
partclone_reiser4_SOURCES = main.c
partclone_reiser4_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_HFSP
sbin_PROGRAMS += partclone.hfsp
partclone_hfsp_SOURCES = main.c
partclone_hfsp_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_APFS
sbin_PROGRAMS += partclone.apfs
partclone_apfs_SOURCES = main.c
partclone_apfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_XFS
sbin_PROGRAMS += partclone.xfs
partclone_xfs_SOURCES = main.c
partclone_xfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_EXFAT
sbin_PROGRAMS += partclone.exfat
partclone_exfat_SOURCES = main.c
partclone_exfat_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_F2FS
sbin_PROGRAMS += partclone.f2fs
partclone_f2fs_SOURCES = main.c
partclone_f2fs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_NILFS2
sbin_PROGRAMS += partclone.nilfs2
partclone_nilfs2_SOURCES = main.c
partclone_nilfs2_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_FAT
sbin_PROGRAMS += partclone.fat
partclone_fat_SOURCES = main.c
partclone_fat_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_NTFS
sbin_PROGRAMS += partclone.ntfs
partclone_ntfs_SOURCES = main.c
partclone_ntfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_UFS
sbin_PROGRAMS += partclone.ufs
partclone_ufs_SOURCES = main.c
partclone_ufs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_VMFS
sbin_PROGRAMS += partclone.vmfs
partclone_vmfs_SOURCES = main.c
partclone_vmfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
sbin_PROGRAMS += partclone.vmfs5
partclone_vmfs5_SOURCES = main.c
partclone_vmfs5_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
sbin_PROGRAMS += partclone.fstype
partclone_fstype_SOURCES = fstype.c
partclone_fstype_CFLAGS = -DVMFS -D_GNU_SOURCE $(UUID_CFLAGS)
partclone_fstype_LDADD = -lvmfs -luuid $(UUID_LIBS)
endif

if ENABLE_JFS
sbin_PROGRAMS += partclone.jfs
partclone_jfs_SOURCES = main.c
partclone_jfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_BTRFS
sbin_PROGRAMS += partclone.btrfs
partclone_btrfs_SOURCES = main.c
partclone_btrfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_MINIX
sbin_PROGRAMS += partclone.minix
partclone_minix_SOURCES = main.c
partclone_minix_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_ZFS
sbin_PROGRAMS += partclone.zfs
partclone_zfs_SOURCES = main.c
partclone_zfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_OPENZFS
sbin_PROGRAMS += partclone.openzfs
partclone_openzfs_SOURCES = main.c
partclone_openzfs_LDADD = $(PTC_CLI_LDADD) $(LIBINTL)
endif

if ENABLE_FUSE
sbin_PROGRAMS += partclone.imgfuse
partclone_imgfuse_SOURCES = fuseimg.c
partclone_imgfuse_CPPFLAGS = $(AM_CPPFLAGS) $(FUSE_CFLAGS)
partclone_imgfuse_LDADD = $(FUSE_LIBS) $(PTC_CLI_LDADD) $(LIBINTL)
if ENABLE_STATIC
partclone_imgfuse_LDADD += -ldl
endif
endif

if ENABLE_BASH_COMPLETION
dist_bashcomp_DATA = partclone-completion

install-data-hook:
	mv $(DESTDIR)$(bashcompdir)/partclone-completion $(DESTDIR)$(bashcompdir)/partclone

uninstall-hook:
	rm -f $(DESTDIR)$(bashcompdir)/partclone
endif

install-exec-hook:
if ENABLE_EXTFS
	$(LN_S) -f partclone.extfs $(DESTDIR)$(sbindir)/partclone.ext2
	$(LN_S) -f partclone.extfs $(DESTDIR)$(sbindir)/partclone.ext3
	$(LN_S) -f partclone.extfs $(DESTDIR)$(sbindir)/partclone.ext4
	$(LN_S) -f partclone.extfs $(DESTDIR)$(sbindir)/partclone.ext4dev
endif
if ENABLE_HFSP
	$(LN_S) -f partclone.hfsp $(DESTDIR)$(sbindir)/partclone.hfs+
	$(LN_S) -f partclone.hfsp $(DESTDIR)$(sbindir)/partclone.hfsplus
endif
if ENABLE_NTFS
	$(LN_S) -f partclone.ntfsfixboot $(DESTDIR)$(sbindir)/partclone.ntfsreloc
endif
if ENABLE_FAT
	$(LN_S) -f partclone.fat $(DESTDIR)$(sbindir)/partclone.fat12
	$(LN_S) -f partclone.fat $(DESTDIR)$(sbindir)/partclone.fat16
	$(LN_S) -f partclone.fat $(DESTDIR)$(sbindir)/partclone.fat32
	$(LN_S) -f partclone.fat $(DESTDIR)$(sbindir)/partclone.vfat
endif
if ENABLE_VMFS
	$(LN_S) -f partclone.vmfs $(DESTDIR)$(sbindir)/partclone.VMFS_volume_member
	$(LN_S) -f partclone.vmfs $(DESTDIR)$(sbindir)/partclone.vmfs3
endif

uninstall-local:
if ENABLE_EXTFS
	$(RM) -f $(sbindir)/partclone.ext4dev
	$(RM) -f $(sbindir)/partclone.ext4
	$(RM) -f $(sbindir)/partclone.ext3
	$(RM) -f $(sbindir)/partclone.ext2
endif
if ENABLE_HFSP
	$(RM) -f $(sbindir)/partclone.hfs+
	$(RM) -f $(sbindir)/partclone.hfsplus
endif
if ENABLE_FAT
	$(RM) -f $(sbindir)/partclone.fat12
	$(RM) -f $(sbindir)/partclone.fat16
	$(RM) -f $(sbindir)/partclone.fat32
	$(RM) -f $(sbindir)/partclone.vfat
endif
if ENABLE_NTFS
	$(RM) -f $(sbindir)/partclone.ntfsreloc
endif
if ENABLE_VMFS
	$(RM) -f $(sbindir)/partclone.VMFS_volume_member
endif

MAINTAINERCLEANFILES = Makefile.in
