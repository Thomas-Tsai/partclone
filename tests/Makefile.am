AUTOMAKE_OPTIONS = serial-tests

TESTS = dd.test
TESTS += zero_size.test
TESTS += ptc-client-test
TESTS += ptc-reader-test
TESTS += ptc-plugin-test.sh

check_PROGRAMS = \
	ptc-client-test \
	ptc-reader-test \
	ptc-plugin-test

AM_CPPFLAGS = -I$(top_srcdir)/lib -D_FILE_OFFSET_BITS=64
PTC_TEST_LDADD = $(top_builddir)/lib/libpartclone.la

ptc_client_test_SOURCES = ptc-client-test.c
ptc_client_test_LDADD = $(PTC_TEST_LDADD) -lpthread
ptc_reader_test_SOURCES = ptc-reader-test.c
ptc_reader_test_LDADD = $(PTC_TEST_LDADD)
ptc_plugin_test_SOURCES = ptc-plugin-test.c
ptc_plugin_test_LDADD = $(PTC_TEST_LDADD)

# Fake backend modules used by ptc-plugin-test.sh.  They are built into
# tests/.libs so that PARTCLONE_PLUGIN_DIR sees only these fixtures.
check_LTLIBRARIES = \
	libpartclone_fixture_valid.la \
	libpartclone_fixture_badabi.la \
	libpartclone_fixture_badsize.la \
	libpartclone_fixture_nofn.la

FIXTURE_LDFLAGS = -module -avoid-version -rpath $(abs_builddir)/.libs

libpartclone_fixture_valid_la_SOURCES = ptc-plugin-fixture.c
libpartclone_fixture_valid_la_CPPFLAGS = $(AM_CPPFLAGS) -DPLUGIN_NAME='"fixture_valid"'
libpartclone_fixture_valid_la_LDFLAGS = $(FIXTURE_LDFLAGS)

libpartclone_fixture_badabi_la_SOURCES = ptc-plugin-fixture.c
libpartclone_fixture_badabi_la_CPPFLAGS = $(AM_CPPFLAGS) -DPLUGIN_NAME='"fixture_badabi"' -DPLUGIN_BAD_ABI
libpartclone_fixture_badabi_la_LDFLAGS = $(FIXTURE_LDFLAGS)

libpartclone_fixture_badsize_la_SOURCES = ptc-plugin-fixture.c
libpartclone_fixture_badsize_la_CPPFLAGS = $(AM_CPPFLAGS) -DPLUGIN_NAME='"fixture_badsize"' -DPLUGIN_BAD_SIZE
libpartclone_fixture_badsize_la_LDFLAGS = $(FIXTURE_LDFLAGS)

libpartclone_fixture_nofn_la_SOURCES = ptc-plugin-fixture.c
libpartclone_fixture_nofn_la_CPPFLAGS = $(AM_CPPFLAGS) -DPLUGIN_NAME='"fixture_nofn"' -DPLUGIN_MISSING_CALLBACK
libpartclone_fixture_nofn_la_LDFLAGS = $(FIXTURE_LDFLAGS)

if ENABLE_FS_TEST
# covers ntfs, exfat and fat32; skips the filesystems whose mkfs is absent
TESTS += use_backup_boot.test
if ENABLE_EXTFS
TESTS += ext2.test
TESTS += ext3.test
TESTS += ext4.test
endif

if ENABLE_BTRFS
TESTS += btrfs.test
TESTS += btrfs_bgt.test
TESTS += btrfs_trees.test
TESTS += btrfs_multilevel.test
TESTS += btrfs_uninitvalgrind.test
endif

if ENABLE_ZFS
TESTS += zfs.test
endif

if ENABLE_OPENZFS
TESTS += openzfs.test
endif

if ENABLE_FAT
TESTS += fat.test fat_source_change.test
endif

if ENABLE_REISERFS
TESTS += reiserfs.test
endif

if ENABLE_REISER4
TESTS += reiser4.test
endif

if ENABLE_HFSP
TESTS += hfsplus.test
endif

if ENABLE_XFS
TESTS += xfs.test
TESTS += xfs_bigfs.test
endif

if ENABLE_EXFAT
TESTS += exfat.test
TESTS += exfat_last_clusters.test
endif

if ENABLE_F2FS
TESTS += f2fs.test
endif

if ENABLE_NTFS
TESTS += ntfs.test
TESTS += ntfs_backup_bootsector.test
TESTS += ntfs_partial_tail.test
endif

#if ENABLE_UFS
#TESTS += ufs.test
#endif

#if ENABLE_VMFS
#TESTS += vmfs.test
#endif

if ENABLE_JFS
TESTS += jfs.test
endif

if ENABLE_NILFS2
#TESTS += nilfs2.test
endif

if ENABLE_NCURSESW
TESTS += ncursesw.test
endif
endif

if ENABLE_FEATURE_TEST
if ENABLE_NCURSESW
TESTS += ncursesw.test
TESTS += ncurses_resize.test
endif
if ENABLE_EXTFS
TESTS += jsonprogress.test
endif
TESTS += btfile.test
TESTS += info.test
TESTS += quiet.test
TESTS += pipe.test
#TESTS += offset.test
TESTS += note.test
TESTS += imager.test
TESTS += domain.test
TESTS += checksum.test
endif

EXTRA_DIST = fat_source_change.c ncurses_resize.c security_poc.c \
	ptc-client-test.c ptc-reader-test.c \
	ptc-plugin-fixture.c ptc-plugin-test.c \
	ptc-plugin-test.sh
CLEANFILES = floppy*
MAINTAINERCLEANFILES = Makefile.in
