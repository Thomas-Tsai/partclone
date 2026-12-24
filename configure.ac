AC_INIT([Partclone],[0.3.56],[thomas@clonezilla.org])

#condition for CPU target
AC_CANONICAL_TARGET
AM_CONDITIONAL([X64], [test "$target_cpu" = x86_64])
AM_INIT_AUTOMAKE([-Wall foreign subdir-objects])
AC_CONFIG_MACRO_DIRS([m4])
LT_INIT
AM_PROG_AR
AM_GNU_GETTEXT_VERSION([0.19])
AM_GNU_GETTEXT([external])
AC_PROG_CC
AC_PROG_CXX
AM_PROG_CC_C_O
AM_PROG_AS
AC_PROG_INSTALL
AC_PATH_PROG(RM, rm, rm)
AC_PROG_LN_S
AC_PROG_MKDIR_P

# Enable large file support.
AC_SYS_LARGEFILE

# default value##
supported_fs=""

##enable-all##
AC_ARG_ENABLE([all],
    AS_HELP_STRING(
        [--enable-all],
        [enable all supported file system])
)
AM_CONDITIONAL(ENABLE_ALL, test "$enable_all" = yes)
if test "$enable_all" = "yes"; then
enable_fuse="yes"
enable_ublk="yes"
enable_xfs="yes"
enable_extfs="yes"
enable_reiserfs="yes"
enable_reiser4="yes"
enable_hfsp="yes"
enable_apfs="yes"
enable_fat="yes"
enable_exfat="yes"
enable_ntfs="yes"
enable_ufs="yes"
enable_vmfs="yes"
enable_jfs="yes"
enable_btrfs="yes"
enable_minix="yes"
enable_f2fs="yes"
enable_nilfs2="yes"
fi

ORIGINAL_CFLAGS="$CFLAGS"
AC_SUBST(ORIGINAL_CFLAGS)

if test "x$GCC" = "xyes"; then
  case " $CFLAGS " in
  *[\ \	]-Wall[\ \	]*) ;;
  *) CFLAGS="$CFLAGS -Wall" ;;
  esac
fi

##static linking##
AC_ARG_ENABLE([static-linking],
    AS_HELP_STRING(
        [--enable-static-linking],
        [enable static linking])
)
AM_CONDITIONAL(ENABLE_STATIC, test "$enable_static_linking" = yes)
if test "$enable_static_linking" = yes; then
  AC_DEFINE([BTRFS_STATIC_BUILD], [1], [Define if building btrfs statically with system libs])
fi

dnl Check for uuid
PKG_CHECK_MODULES([UUID], [uuid], [], [AC_MSG_ERROR([uuid library not found])])

## Intel ISA-L ##
AC_ARG_ENABLE([isal],
    AS_HELP_STRING(
        [--enable-isal],
        [enable Intel ISA-L for optimized CRC32])
)
## libisal do not have static linking now(20251113) ##
if test "$enable_isal" = "yes" -a "$enable_static_linking" != yes; then
    dnl Check for Intel ISA-L (for optimized CRC32)
    AS_MESSAGE([checking  for isal library ... ...])
    PKG_CHECK_MODULES([ISAL], [libisal], [HAVE_ISAL=1], [HAVE_ISAL=0])
    if test "$HAVE_ISAL" = "1"; then
        AC_DEFINE([HAVE_ISAL], [1], [Intel ISA-L library available])
    else
        AC_MSG_ERROR([*** Intel ISA-L library (libisal) not found])
    fi
fi

## xxhash ##
AC_ARG_ENABLE([xxhash],
    AS_HELP_STRING(
        [--disable-xxhash],
        [disable xxhash for checksum])
)
AM_CONDITIONAL(ENABLE_XXHASH, test "$enable_xxhash" != no)
if test "$enable_xxhash" != no; then
    dnl Check for xxhash
    AS_MESSAGE([checking for xxhash library ...])
    PKG_CHECK_MODULES([XXHASH], [libxxhash], [HAVE_XXHASH=1], [HAVE_XXHASH=0])
    if test "$HAVE_XXHASH" = "1"; then
        AC_DEFINE([HAVE_XXHASH], [1], [xxhash library available])
    else
        AC_MSG_ERROR([*** xxhash library (libxxhash) not found])
    fi
fi

uuidcfg=`pkg-config --cflags --libs uuid`

AC_ARG_ENABLE([fuse],
    AS_HELP_STRING(
        [--enable-fuse],
        [enable imgfuse, mount image file to block files])
)
AM_CONDITIONAL(ENABLE_FUSE, test "$enable_fuse" = yes)
if test "$enable_fuse" = "yes"; then
AS_MESSAGE([checking  for FUSE3 Library and Header files ... ...])
    PKG_CHECK_MODULES([FUSE], [fuse3], [], [AC_MSG_ERROR([FUSE3 library not found])])
    fusecfg=`pkg-config --cflags --libs fuse3`
AC_MSG_CHECKING(version of FUSE)

AC_COMPUTE_INT([fuse_version_major], [FUSE_MAJOR_VERSION], [[
#define FUSE_USE_VERSION 31
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include <fuse3/fuse.h>
]],
    AC_MSG_FAILURE([fuse3/fuse.h: could not determine 'FUSE_MAJOR_VERSION' value]))
AC_COMPUTE_INT([fuse_version_minor], [FUSE_MINOR_VERSION], [[
#define FUSE_USE_VERSION 31
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include <fuse3/fuse.h>
]],
    AC_MSG_FAILURE([fuse3/fuse.h: could not determine 'FUSE_MINOR_VERSION' value]))
fuse_version="${fuse_version_major}.${fuse_version_minor}"
AC_MSG_RESULT([$fuse_version])
fi

##ublk##
AC_ARG_ENABLE([ublk],
    AS_HELP_STRING(
        [--enable-ublk],
        [enable partclone.ublkimg, mount image file as read-only ublk block device])
)
AM_CONDITIONAL(ENABLE_UBLK, test "$enable_ublk" = yes)
AC_ARG_ENABLE([ublk-vendor],
    AS_HELP_STRING(
        [--disable-ublk-vendor],
        [do not fall back to the bundled libublksrv copy in src/ublksrv/])
)
use_ublk_vendor=no
if test "$enable_ublk" = "yes"; then
AS_MESSAGE([checking  for libublksrv Library and Header files ... ...])
    PKG_CHECK_MODULES([UBLKSRV], [ublksrv], [],
        [if test "$enable_ublk_vendor" != "no"; then
             use_ublk_vendor=yes
             UBLKSRV_CFLAGS="-I\$(top_srcdir)/src/ublksrv/include -DUBLKSRV_INTERNAL_H_ -D_GNU_SOURCE"
             UBLKSRV_LIBS=""
             PKG_CHECK_MODULES([LIBURING], [liburing], [],
                 [AC_MSG_ERROR([liburing not found; it is required to build the bundled libublksrv (package liburing-dev)])])
             UBLKSRV_CFLAGS="$UBLKSRV_CFLAGS $LIBURING_CFLAGS"
             UBLKSRV_LIBS="$LIBURING_LIBS"
             AC_MSG_NOTICE([using the bundled libublksrv copy from src/ublksrv/])
         else
             AC_MSG_ERROR([libublksrv not found. Build and install ublksrv from source (https://github.com/ublk-org/ublksrv), allow the bundled copy (it is in src/ublksrv/), or configure without --enable-ublk.])
         fi])
    ublkcfg=`pkg-config --cflags --libs ublksrv 2>/dev/null || echo "bundled libublksrv"`
fi
AM_CONDITIONAL([ENABLE_UBLK_VENDOR], [test "$use_ublk_vendor" = yes])

AC_CHECK_LIB([pthread], [pthread_create], [], AC_MSG_ERROR([*** pthread library (libpthread) not found]))

##ext2/3##
AC_ARG_ENABLE([extfs],
    AS_HELP_STRING(
        [--enable-extfs],
        [enable ext2/3/4 file system])
)
AM_CONDITIONAL(ENABLE_EXTFS, test "$enable_extfs" = yes)

if test "$enable_extfs" = "yes"; then
#check library of some filesystems
dnl Check for EXT2/3
AS_MESSAGE([checking  for EXT2/3 Library and Header files ... ...])
AC_CHECK_HEADERS([ext2fs/ext2fs.h], ,
  AC_MSG_ERROR([*** EXT2/3 header files (ext2fs/ext2fs.h) not found])
)
AC_CHECK_LIB([com_err], [com_err])
AC_CHECK_LIB([ext2fs], [ext2fs_initialize], [:],
    AC_MSG_ERROR([*** EXT2/3 library (libext2fs) not found]))

AC_MSG_CHECKING(version of libextfs)
PKG_CHECK_MODULES([EXT2FS], [ext2fs], [extfs_version=`pkg-config --modversion ext2fs`], )
supported_fs=$supported_fs" extfs"

fi
#end of check extfs

##XFS##
AC_ARG_ENABLE([xfs],
    AS_HELP_STRING(
        [--enable-xfs],
        [enable XFS file system])
)
AM_CONDITIONAL(ENABLE_XFS, test "$enable_xfs" = yes)

if test "$enable_xfs" = "yes"; then
supported_fs=$supported_fs" xfs"
xfs_version="build-in (xfsprogs-6.13.0)"
PKG_CHECK_MODULES([URCU], [liburcu], [], [AC_MSG_ERROR([liburcu library not found, required for XFS support])])
fi
#end of check xfs

##reiserfs##
AC_ARG_ENABLE([reiserfs],
    AS_HELP_STRING(
        [--enable-reiserfs],
        [enable REISERFS 3.6/3.6 file system])
)
AC_ARG_WITH([reiserfs-backend],
    AS_HELP_STRING(
        [--with-reiserfs-backend=auto|lib|builtin],
        [reiserfs backend: lib = system progsreiserfs, builtin = built-in clean-room parser (default: auto)]),
    [reiserfs_backend=$withval],
    [reiserfs_backend=auto]
)
AS_IF([test "x$reiserfs_backend" != "xauto" && test "x$reiserfs_backend" != "xlib" && test "x$reiserfs_backend" != "xbuiltin"],
    [AC_MSG_ERROR([invalid --with-reiserfs-backend value: $reiserfs_backend (use auto, lib or builtin)])]
)
if test "$enable_reiserfs" = "yes"; then

dnl Check for REISERFS
dnl When the system progsreiserfs (libreiserfs/libdal) is available it is used
dnl (same behavior as older partclone releases); otherwise the built-in
dnl clean-room parser is used, so reiserfs support always builds.
if test "$reiserfs_backend" != "builtin"; then
AS_MESSAGE([checking  for Reiserfs Library and Header files ... ...])
have_reiserfs_lib="no"
AC_CHECK_HEADERS([reiserfs/reiserfs.h],
  [AC_CHECK_LIB([dal], [file_dal_open],
    [AC_CHECK_LIB([reiserfs], [reiserfs_fs_open],
      [have_reiserfs_lib="yes"], [], [-ldal])])])
if test "$reiserfs_backend" = "lib" && test "$have_reiserfs_lib" != "yes"; then
    AC_MSG_ERROR([reiserfs backend "lib" requested but progsreiserfs (libreiserfs/libdal) was not found])
fi
if test "$have_reiserfs_lib" = "yes"; then
    reiserfs_backend="lib"
else
    reiserfs_backend="builtin"
fi
fi
supported_fs=$supported_fs" reiserfs"
if test "$reiserfs_backend" = "lib"; then
reiserfs_version="unknown, suggest 0.3.0.5 (system progsreiserfs)"
else
reiserfs_version="build-in (clean-room)"
fi

fi
AM_CONDITIONAL(ENABLE_REISERFS, test "$enable_reiserfs" = yes)
AM_CONDITIONAL(REISERFS_BACKEND_LIB, test "$reiserfs_backend" = lib)
#end of check reiserfs

##reiser4##
AC_ARG_ENABLE([reiser4],
    AS_HELP_STRING(
        [--enable-reiser4],
        [enable Reiser4 file system])
)
AC_ARG_WITH([reiser4-backend],
    AS_HELP_STRING(
        [--with-reiser4-backend=auto|lib|builtin],
        [reiser4 backend: lib = system libreiser4/libaal, builtin = built-in clean-room parser (default: auto)]),
    [reiser4_backend=$withval],
    [reiser4_backend=auto]
)
AS_IF([test "x$reiser4_backend" != "xauto" && test "x$reiser4_backend" != "xlib" && test "x$reiser4_backend" != "xbuiltin"],
    [AC_MSG_ERROR([invalid --with-reiser4-backend value: $reiser4_backend (use auto, lib or builtin)])]
)
if test "$enable_reiser4" = "yes"; then

dnl Check for REISER4
dnl When the system libreiser4/libaal is available it is used (same behavior
dnl as older partclone releases); otherwise the built-in clean-room parser is
dnl used, so reiser4 support always builds.
if test "$reiser4_backend" != "builtin"; then
AS_MESSAGE([checking  for Reiser4 Library and Header files ... ...])
have_reiser4_lib="no"
AC_CHECK_HEADERS([reiser4/libreiser4.h],
  [AC_CHECK_LIB([aal], [aal_device_open],
    [AC_CHECK_LIB([reiser4], [libreiser4_init],
      [have_reiser4_lib="yes"], [], [-laal])])])
if test "$reiser4_backend" = "lib" && test "$have_reiser4_lib" != "yes"; then
    AC_MSG_ERROR([reiser4 backend "lib" requested but libreiser4/libaal was not found])
fi
if test "$have_reiser4_lib" = "yes"; then
    reiser4_backend="lib"
else
    reiser4_backend="builtin"
fi
fi
fi
AM_CONDITIONAL(ENABLE_REISER4, test "$enable_reiser4" = yes)
AM_CONDITIONAL(REISER4_BACKEND_LIB, test "$reiser4_backend" = lib)
if test "$enable_reiser4" = "yes"; then
supported_fs=$supported_fs" reiser4"
if test "$reiser4_backend" = "lib"; then
reiser4_version="unknown, suggest 1.0.6 (system libreiser4)"
else
reiser4_version="build-in (clean-room)"
fi
fi
#end of check reiser4

##hfs plus##
AC_ARG_ENABLE([hfsp],
    AS_HELP_STRING(
        [--enable-hfsp],
        [enable HFS plus file system])
)
AM_CONDITIONAL(ENABLE_HFSP, test "$enable_hfsp" = yes)

if test "$enable_hfsp" = "yes"; then
supported_fs=$supported_fs" hfs-plus"
hfs_plus_version="build-in"
fi
#end of check hfsplus

##apfs##
AC_ARG_ENABLE([apfs],
    AS_HELP_STRING(
        [--enable-apfs],
        [enable APFS file system])
)
AM_CONDITIONAL(ENABLE_APFS, test "$enable_apfs" = yes)

if test "$enable_apfs" = "yes"; then
supported_fs=$supported_fs" apfs"
apfs_version="build-in"
fi
#end of check hfsplus

##fat##
AC_ARG_ENABLE([fat],
    AS_HELP_STRING(
        [--enable-fat],
        [enable FAT file system])
)
AM_CONDITIONAL(ENABLE_FAT, test "$enable_fat" = yes)

if test "$enable_fat" = "yes"; then
supported_fs=$supported_fs" fat"
fat_version="build-in"
fi
#end of check fat

##exfat##
AC_ARG_ENABLE([exfat],
    AS_HELP_STRING(
        [--enable-exfat],
        [enable EXFAT file system])
)
AM_CONDITIONAL(ENABLE_EXFAT, test "$enable_exfat" = yes)

if test "$enable_exfat" = "yes"; then
supported_fs=$supported_fs" exfat"
exfat_version="build-in"
fi
#end of check exfat

##f2fs##
AC_ARG_ENABLE([f2fs],
    AS_HELP_STRING(
        [--enable-f2fs],
        [enable f2fs file system])
)

AM_CONDITIONAL(ENABLE_F2FS, test "$enable_f2fs" = yes)

supported_fs=$supported_fs" f2fs"
f2fs_version="build-in 1.16"

##end of check f2fs

##nilfs2##
AC_ARG_ENABLE([nilfs2],
    AS_HELP_STRING(
        [--enable-nilfs2],
        [enable nilfs2 file system])
)
AM_CONDITIONAL(ENABLE_NILFS2, test "$enable_nilfs2" = yes)

if test "$enable_nilfs2" = "yes"; then
dnl Check headers which depended by NILFS2
AS_MESSAGE([checking  for NILFS2 header files ... ...])
AC_CHECK_HEADERS([ctype.h fcntl.h grp.h libintl.h limits.h linux/magic.h \
		  linux/types.h locale.h mntent.h mqueue.h paths.h pwd.h \
		  semaphore.h stdlib.h string.h strings.h sys/ioctl.h \
		  sys/mount.h sys/time.h syslog.h sys/stat.h time.h unistd.h])
AC_CHECK_HEADERS([nilfs.h], ,
  AC_MSG_ERROR([*** nilfs2 header files (nilfs.h) not found])
)

AC_CHECK_LIB([nilfs], [nilfs_open], [:],
    AC_MSG_ERROR([*** nilfs2 depend library (libnilfs) not found]))

AC_CHECK_TYPES([struct nilfs_layout], [], [], [#include <nilfs.h>])
AC_CHECK_FUNCS([nilfs_get_layout])

supported_fs=$supported_fs" nilfs2"
nilfs2_version="unknown, suggest 2.3.2"
fi
#end of check nilfs2


##NTFS##
AC_ARG_ENABLE([ntfs],
    AS_HELP_STRING(
        [--enable-ntfs],
        [enable NTFS file system])
)

if test "$enable_ntfs" = "yes"; then
    ntfs_3g_h=0
    ntfs_3g_l=0
    ntfsprogs_h=0
    ntfsprogs_l=0

    dnl fix the compilation with gcc-14
    AC_DEFINE(HAVE_TIME_H)

    #check library of some filesystems
    dnl Check for NTFS-3g
    AS_MESSAGE([checking  for NTFS-3g Library and Header files ... ...])
    AC_CHECK_HEADERS([sys/time.h sys/stat.h time.h])
    AC_CHECK_HEADERS([ntfs-3g/misc.h], ntfs_3g_h=1,
    AC_MSG_WARN([*** NTFS(libntfs-3g-dev) header not found]))
    AC_CHECK_LIB([ntfs-3g], [ntfs_mount], ntfs_3g_l=1,
    AC_MSG_WARN([*** ntfs depend library (libntfs-3g) not found]))

    dnl Check for NTFSPROGS
    AS_MESSAGE([checking  for NTFS Library and Header files ... ...])
    AC_CHECK_HEADERS([ntfs/version.h], ntfsprogs_h=1,
    AC_MSG_WARN([*** NTFS(ntfsprogs) header not found]))
    AC_CHECK_LIB([ntfs], [ntfs_mount], ntfsprogs_l=1,
    AC_MSG_WARN([*** ntfsprogs library (libntfs) not found]))
fi

AM_CONDITIONAL(ENABLE_NTFS_3G, test "$ntfs_3g_l" = 1)
AM_CONDITIONAL(ENABLE_NTFS_PROGS, test "$ntfsprogs_l" = 1)
AM_CONDITIONAL(ENABLE_NTFS, test "$ntfsprogs_l" = 1 -o "$ntfs_3g_l" = 1)
define_ntfs_version="ntfs-3g"
if test "$ntfs_3g_h" = 1 -a "$ntfs_3g_l" = 1; then
    supported_fs=$supported_fs" ntfs"
    ntfs_version="ntfs-3g"
    PKG_CHECK_MODULES([NTFS], [libntfs-3g >= 2010], [ntfs_version=`pkg-config --modversion libntfs-3g`])
elif test "$ntfsprogs_h" = 1 -a "$ntfsprogs_l" = 1; then
    ntfs_version="unknown ntfsprogs, suggest 0:9:0"
fi
#end of check ntfs


##UFS##
AC_ARG_ENABLE([ufs],
    AS_HELP_STRING(
        [--enable-ufs],
        [enable UFS(1/2) file system])
)
AM_CONDITIONAL(ENABLE_UFS, test "$enable_ufs" = yes)

if test "$enable_ufs" = "yes"; then
#check library of some filesystems

dnl Check for UFS 
AS_MESSAGE([checking  for UFS Library ... ...])
AC_CHECK_LIB([ufs], [ufs_disk_fillout], [:],
        AC_MSG_ERROR([*** ufs depend library (libufs2) not found]))
supported_fs=$supported_fs" ufs"
ufs_version="unknown, suggest 7.0-2"
fi
#end of check ufs

##VMFS##
AC_ARG_ENABLE([vmfs],
    AS_HELP_STRING(
        [--enable-vmfs],
        [enable vmfs file system])
)
AM_CONDITIONAL(ENABLE_VMFS, test "$enable_vmfs" = yes)

if test "$enable_vmfs" = "yes"; then
#check library of some filesystems

dnl Check for VMFS 
##AS_MESSAGE([checking  for VMFS Library and Header files ... ...])
##AC_CHECK_HEADERS([uuid/uuid.h vmfs/vmfs.h], ,
##   AC_MSG_ERROR([*** VMFS(vmfs-tools) header not found]))
AS_MESSAGE([checking for VMFS Library files ... ...])
AC_CHECK_LIB([vmfs -luuid], [vmfs_host_init], [:],
        AC_MSG_ERROR([*** vmfs depend library (libvmfs) not found]))
supported_fs=$supported_fs" vmfs"
vmfs_version="unknown"
fi
#end of check vmfs

##JFS##
AC_ARG_ENABLE([jfs],
    AS_HELP_STRING(
        [--enable-jfs],
        [enable jfs file system])
)
AM_CONDITIONAL(ENABLE_JFS, test "$enable_jfs" = yes)

if test "$enable_jfs" = "yes"; then
#check library of some filesystems

dnl Check for JFS 
##AS_MESSAGE([checking  for JFS Library and Header files ... ...])
##AC_CHECK_HEADERS([uuid/uuid.h jfs/jfs_superblock.h], ,
##   AC_MSG_ERROR([*** JFS(libjfs) header not found]))
AS_MESSAGE([checking for JFS Library files ... ...])
AC_CHECK_LIB([jfs -luuid], [ujfs_get_superblk], [:],
        AC_MSG_ERROR([*** jfs depend library (libjfs) not found]))
supported_fs=$supported_fs" jfs"
jfs_version="unknown, suggest 1.1.12"
fi
#end of check jfs

##btrfs##
AC_ARG_ENABLE([btrfs],
    AS_HELP_STRING(
        [--enable-btrfs],
        [enable btrfs file system])
)
AM_CONDITIONAL(ENABLE_BTRFS, test "$enable_btrfs" = yes)

if test "$enable_btrfs" = yes; then

AC_CHECK_HEADERS([blkid/blkid.h],,
AC_MSG_ERROR([*** btrfs depend library (libblkid-dev) header not found]))
supported_fs=$supported_fs" btrfs"
btrfs_version="unknown"
fi


#end of check btrfs

##zfs## (clean-room parser: no CDDL dependencies, mainline)
AC_ARG_ENABLE([zfs],
    AS_HELP_STRING(
        [--enable-zfs],
        [enable ZFS file system via clean-room parser (no CDDL deps)])
)
AM_CONDITIONAL(ENABLE_ZFS, test "$enable_zfs" = yes)

if test "$enable_zfs" = yes; then

AC_CHECK_HEADERS([lz4.h], [],
    AC_MSG_ERROR([*** lz4.h not found - install liblz4-dev]))
AC_CHECK_LIB([lz4], [LZ4_decompress_safe], [:],
    AC_MSG_ERROR([*** liblz4 not found - install liblz4-dev]))
AC_CHECK_HEADERS([zlib.h], [],
    AC_MSG_ERROR([*** zlib.h not found - install zlib1g-dev]))
AC_CHECK_LIB([z], [inflateInit2_], [:],
    AC_MSG_ERROR([*** zlib not found - install zlib1g-dev]))

supported_fs=$supported_fs" zfs"
zfs_version="clean-room (liblz4 + zlib only)"
fi

#end of check zfs

##openzfs## (CDDL-linked fallback via libzfslinux-dev)
AC_ARG_ENABLE([openzfs],
    AS_HELP_STRING(
        [--enable-openzfs],
        [enable ZFS file system via OpenZFS libraries (CDDL; requires libzfslinux-dev)])
)
AM_CONDITIONAL(ENABLE_OPENZFS, test "$enable_openzfs" = yes)

if test "$enable_openzfs" = yes; then

dnl Headers shipped by libzfslinux-dev. AC_CHECK_HEADERS would fail because
dnl OpenZFS headers need _LARGEFILE64_SOURCE / _GNU_SOURCE in CPPFLAGS.
dnl Do a file existence check instead, then verify linkage with AC_CHECK_LIB.
AC_CHECK_FILE([/usr/include/libzfs/sys/zfs_context.h],,
    AC_MSG_ERROR([*** libzfs/sys/zfs_context.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/sys/spa.h],,
    AC_MSG_ERROR([*** libzfs/sys/spa.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/sys/spa_impl.h],,
    AC_MSG_ERROR([*** libzfs/sys/spa_impl.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/sys/vdev_impl.h],,
    AC_MSG_ERROR([*** libzfs/sys/vdev_impl.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/sys/dmu_traverse.h],,
    AC_MSG_ERROR([*** libzfs/sys/dmu_traverse.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/libzutil.h],,
    AC_MSG_ERROR([*** libzfs/libzutil.h not found - install libzfslinux-dev]))
AC_CHECK_FILE([/usr/include/libzfs/zfeature_common.h],,
    AC_MSG_ERROR([*** libzfs/zfeature_common.h not found - install libzfslinux-dev]))

dnl Make sure the libraries exist.
AC_CHECK_LIB([zpool], [kernel_init], [:],
    AC_MSG_ERROR([*** libzpool not found - install libzfslinux-dev]))
AC_CHECK_LIB([zfs], [zpool_find_config], [:],
    AC_MSG_ERROR([*** libzfs not found - install libzfslinux-dev]))
AC_CHECK_LIB([zfs_core], [lzc_snapshot], [:],
    AC_MSG_ERROR([*** libzfs_core not found - install libzfslinux-dev]))
AC_CHECK_LIB([nvpair], [nvlist_lookup_string], [:],
    AC_MSG_ERROR([*** libnvpair not found - install libzfslinux-dev]))
AC_CHECK_LIB([uutil], [uu_error], [:],
    AC_MSG_ERROR([*** libuutil not found - install libzfslinux-dev]))

dnl libzfs/libzpool pull in these libraries (see libzfs_core.pc
dnl Requires.private/Libs.private); they are also linked directly by
dnl partclone.openzfs in src/Makefile.am. libcrypto/zlib/libzstd are already
dnl checked globally above.
AC_CHECK_LIB([udev], [udev_device_get_devnode], [:],
    AC_MSG_ERROR([*** libudev not found - install libudev-dev]))
AC_CHECK_LIB([blkid], [blkid_get_cache], [:],
    AC_MSG_ERROR([*** libblkid not found - install libblkid-dev]))
AC_CHECK_LIB([uuid], [uuid_generate], [:],
    AC_MSG_ERROR([*** libuuid not found - install uuid-dev]))
AC_CHECK_LIB([tirpc], [xdr_void], [:],
    AC_MSG_ERROR([*** libtirpc not found - install libtirpc-dev]))

supported_fs=$supported_fs" openzfs"
openzfs_version="unknown (CDDL, uses libzfslinux-dev)"
fi

#end of check openzfs

##minix##
AC_ARG_ENABLE([minix],
    AS_HELP_STRING(
        [--enable-minix],
        [enable minix file system])
)
AM_CONDITIONAL(ENABLE_MINIX, test "$enable_minix" = yes)

if test "$enable_minix" = "yes"; then
supported_fs=$supported_fs" minix"
minix_version="build-in"
fi
#end of check minix


##libncursesw##
AC_ARG_ENABLE([ncursesw],
    AS_HELP_STRING(
        [--enable-ncursesw],
        [enable TEXT User Interface])
)
AM_CONDITIONAL(ENABLE_NCURSESW, test "$enable_ncursesw" = yes)

if test "$enable_ncursesw" = "yes"; then

dnl Check for NCURSESW
AS_MESSAGE([checking  for Ncursesw Library and Header files ... ...])
AC_CHECK_HEADERS([ncurses.h], ,
    AC_MSG_ERROR([*** ncurses header files (ncurses.h) not found])
)
AC_CHECK_LIB([ncursesw], [initscr], ,
    AC_MSG_ERROR([*** Ncursesw library (libncursesw5) not found]))
fi

##libcrypto##
PKG_CHECK_MODULES([OPENSSL], [openssl],, [AC_MSG_ERROR([openssl not found])])
dnl Static libcrypto from OpenSSL 3.5 (Ubuntu 26.04) references jitterentropy symbols
if test "$enable_static_linking" = yes; then
    AC_CHECK_LIB([jitterentropy], [jent_entropy_collector_alloc],
        [OPENSSL_LIBS="$OPENSSL_LIBS -ljitterentropy"],
        [AC_MSG_WARN([static build: libjitterentropy not found - install libjitterentropy3-dev if libcrypto.a needs it])])
fi
save_LIBS="$LIBS"
LIBS="$LIBS $OPENSSL_LIBS"
AC_CHECK_FUNCS([EVP_MD_CTX_new EVP_MD_CTX_create EVP_MD_CTX_reset])
LIBS="$save_LIBS"
PKG_CHECK_MODULES([ZLIB], [zlib],, [AC_MSG_ERROR([zlib not found])])
PKG_CHECK_MODULES([ZSTD], [libzstd],, [AC_MSG_ERROR([libzstd not found])])

##libm##
AC_CHECK_DECLS([isnormal], [], [], [[#include <math.h>]])
if test "$ac_cv_have_decl_isnormal" = "yes" ; then
    AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <math.h>]], [[float f = 0.0; return isnormal(f)]])],[],[LIBS="$LIBS -lm"])
fi

# fix bug #1093194
AC_CHECK_HEADERS([byteswap.h], ,
    AC_MSG_ERROR([*** byteswap header file (byteswap.h) not found]))

## libtinfo ##
AC_CHECK_FUNCS([memfd_create])
AC_CHECK_LIB([tinfo], [setupterm], tinfo=1,
    AC_MSG_WARN([*** tinfo library (libtinfo) not found]))
AM_CONDITIONAL(ENABLE_TINFO, test "$tinfo" = 1)

##memory tracing##
AC_ARG_ENABLE([mtrace],
    AS_HELP_STRING(
        [--enable-mtrace],
        [enable memory tracing])
)
if test "$enable_mtrace" = "yes"; then
AC_CHECK_HEADERS([mtrace.h], ,
    AC_MSG_ERROR([*** mtrace header file (mtrace.h) not found]))
fi
enable_memtrace=$enable_mtrace
AM_CONDITIONAL(ENABLE_MEMTRACE, test "$enable_memtrace" = yes)


##extra test
AC_ARG_ENABLE([fs-test],
    AS_HELP_STRING(
        [--enable-fs-test],
        [enable file system clone/restore test])
)
AM_CONDITIONAL(ENABLE_FS_TEST, test "$enable_fs_test" = yes)
AM_CONDITIONAL(ENABLE_FEATURE_TEST, test "$enable_feature_test" = yes)

##bash-completion
AC_ARG_WITH([bashcompdir],
    AS_HELP_STRING([--with-bashcompdir=DIR], [Directory for bash completion files]),
    [bashcompdir="$withval"],
    [with_bashcompdir=yes]
)

if test "x$with_bashcompdir" = "xyes"; then
    PKG_CHECK_VAR([bashcompdir], [bash-completion], [completionsdir], [],
        [bashcompdir='${datadir}/bash-completion/completions'])
elif test "x$with_bashcompdir" = "xno"; then
    bashcompdir=""
fi

AC_SUBST([bashcompdir])
AM_CONDITIONAL([ENABLE_BASH_COMPLETION], [test -n "$bashcompdir"])

AC_CONFIG_HEADERS([config.h])
AC_CONFIG_FILES([
	Makefile
	src/Makefile
	po/Makefile.in
	docs/Makefile
	tests/Makefile
	])
AC_OUTPUT

echo ""
echo "Support File System:"
echo "fuse.......... ${enable_fuse:-no}, ${fuse_version:-}"
echo "ext2/3/4...... ${enable_extfs:-no}, ${extfs_version:-}"
echo "reiserfs...... ${enable_reiserfs:-no}, ${reiserfs_version:-}"
echo "reiser4....... ${enable_reiser4:-no}, ${reiser4_version:-}"
echo "xfs........... ${enable_xfs:-no}, ${xfs_version:-}"
echo "ntfs.......... ${enable_ntfs:-no}, ${ntfs_version:-}"
echo "fat12/16/32... ${enable_fat:-no}, ${fat_version:-}"
echo "exfat......... ${enable_exfat:-no}, ${exfat_version:-}"
echo "hfs plus...... ${enable_hfsp:-no}, ${hfs_plus_version:-}"
echo "apfs.......... ${enable_apfs:-no}, ${apfs_version:-}"
echo "ufs .......... ${enable_ufs:-no}, ${ufs_version:-}"
echo "vmfs ......... ${enable_vmfs:-no}, ${vmfs_version:-}"
echo "jfs .......... ${enable_jfs:-no}, ${jfs_version:-}"
echo "btrfs......... ${enable_btrfs:-no}, ${btrfs_version:-}"
echo "minix......... ${enable_minix:-no}, ${minix_version:-}"
echo "f2fs.......... ${enable_f2fs:-no}, ${f2fs_version:-}"
echo "nilfs2.........${enable_nilfs2:-no}, ${nilfs2_version:-}"
echo "zfs........... ${enable_zfs:-no}, ${zfs_version:-}"
echo "openzfs....... ${enable_openzfs:-no}, ${openzfs_version:-}"
#echo $supported_fs
