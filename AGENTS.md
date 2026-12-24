# Partclone Development Guide

This guide helps developers work with the partclone codebase by explaining key setup, build, and development practices.

## Build System

- This is an autotools-based project that uses `configure` to generate Makefiles
- Run `./configure --enable-all` to enable all filesystem support (recommended for development)
- The `configure` script supports conditional compilation for each filesystem
- Use `make` to build all components after configuration
- All binaries are built in the `src/` directory

## Filesystem Support

Partclone supports many filesystems, with separate binaries for each:
- ext2/3/4: partclone.extfs
- xfs: partclone.xfs  
- reiserfs: partclone.reiserfs (clean-room parser built in; system progsreiserfs used if present, --with-reiserfs-backend=auto|lib|builtin)
- reiser4: partclone.reiser4 (clean-room parser built in; system libreiser4/libaal used if present, --with-reiser4-backend=auto|lib|builtin)
- hfs+: partclone.hfsp
- ntfs: partclone.ntfs
- fat12/16/32: partclone.fat
- exfat: partclone.exfat
- ufs: partclone.ufs
- vmfs: partclone.vmfs and partclone.vmfs5
- jfs: partclone.jfs
- btrfs: partclone.btrfs
- minix: partclone.minix
- f2fs: partclone.f2fs
- nilfs2: partclone.nilfs2
- apfs: partclone.apfs
- zfs (stripe pool, single partition vdev): partclone.zfs (requires libzfslinux-dev and libudev-dev)

## Core Binaries

- `partclone.chkimg` - Check image integrity
- `partclone.restore` - Restore images to partitions
- `partclone.info` - Display image information 
- `partclone.dd` - Disk-to-disk clone
- `partclone.imager` - Partition-to-image clone

## Image Format

Partclone uses two image formats:
- v1 (0001) - Original format, used by versions < 0.3.0
- v2 (0002) - Improved format, used since 0.3.0 with better security checks

Security validation has been added for both formats to check critical fields like block_size, totalblock, and usedblocks.

## Development Notes

- Build with ASan (AddressSanitizer) for memory error detection: `./configure CFLAGS="-fsanitize=address -g" LDFLAGS="-fsanitize=address"`
- Image format validation is crucial for security (see SECURITY_TESTING.md)
- Many filesystem implementations are in subdirectories of src/
- The main source files are in src/ with specialized clones per filesystem
- XFS support uses included xfsprogs sources and requires liburcu
- NTFS support requires either libntfs-3g or libntfs (both optional)
- Btrfs support includes internal shared libraries and requires libblkid

## Vendored Code

Some directories hold vendored upstream code that partclone patches in place
and occasionally bulk-upgrades: `src/exfat/` (libexfat, ~2017 vintage),
`src/f2fs/`, `src/btrfs/`, `src/ublksrv/` (libublksrv v1.10, used only when
no system libublksrv is found — see its MAINTENANCE.md; no source
modifications). When working in them:

- Keep changes minimal and additive; avoid reformatting or reordering
  upstream code (diff noise makes future syncs harder)
- Fence partclone-specific code with a marker comment pointing at the
  directory's notes
- `src/exfat/` divergences are tracked in `src/exfat/readme.md`; update that
  list when changing the directory

## Testing

- Security tests for invalid image headers are described in SECURITY_TESTING.md
- Tests use `create_poc.c` to generate malformed images for validation testing