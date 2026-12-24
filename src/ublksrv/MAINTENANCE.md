# Partclone ublksrv Maintenance Guide

The files in `src/ublksrv/` are imported from
[ublk-org/ublksrv](https://github.com/ublk-org/ublksrv) **v1.10**
(commit `1102c141739dca5f8c1dd028d29f12f5f0ffe758`), so that
`partclone.ublkimg` can be built without installing libublksrv
(the library is not packaged in Debian/Ubuntu yet). configure prefers
a system libublksrv via pkg-config and only compiles this bundled
copy when none is found (`--disable-ublk-vendor` turns the fallback
off).

## Upstream Files Imported

- `lib/ublksrv.c`, `lib/ublksrv_cmd.c`, `lib/ublksrv_batch.c`,
  `lib/ublksrv_aio.c`, `lib/utils.c`, `lib/ublksrv_json.cpp`
- `include/ublksrv.h`, `include/ublksrv_priv.h`,
  `include/ublksrv_utils.h`, `include/ublksrv_aio.h`,
  `include/ublk_cmd.h` (kernel uapi copy), `include/nlohmann/json.hpp`
- `COPYING`, `LICENSE` (upstream license texts; library sources are
  dual-licensed "MIT or LGPL-2.1-only", `ublk_cmd.h` is
  "GPL-2.0 WITH Linux-syscall-note or MIT" — the MIT option keeps the
  combination with partclone's GPL-2 straightforward)

The daemon (`ublk` CLI), tests and documentation of upstream are not
imported; partclone.ublkimg is itself the daemon.

## Manual Modifications to Source Files

None. The sources are used verbatim. Note that the library sources
`#include <config.h>` but never reference `HAVE_*` macros, so they
harmlessly pick up partclone's own `config.h`.

## Build Wiring (partclone side)

- Build-time defines: `-DUBLKSRV_INTERNAL_H_` and
  `-I$(top_srcdir)/src/ublksrv/include` (mirroring upstream's
  `lib/Makefile.am`).
- `ublksrv_json.cpp` is C++ (nlohmann/json header-only); linking
  partclone.ublkimg therefore goes through the C++ linker. Under
  `--enable-static-linking` an explicit `-lstdc++ -lm` is added in
  `src/Makefile.am`.
- Runtime dependency: `liburing` (packaged in Debian as
  `liburing-dev`/`liburing2`). Kernel requirement is unchanged:
  6.0+ with `CONFIG_BLK_DEV_UBLK`.

## Sync Procedure

1. Fetch the wanted upstream release.
2. Re-copy the files listed above from upstream `lib/` and
   `include/`, plus `COPYING`/`LICENSE`.
3. Keep partclone-side wiring confined to `configure.ac` and
   `src/Makefile.am`; do not edit vendored sources. If a change
   becomes unavoidable, record it here like `src/xfs/MAINTENANCE.md`
   does.
