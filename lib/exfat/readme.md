# src/exfat/ – Vendored libexfat with local divergences

This directory is a vendored copy of **libexfat** (the FUSE exFAT
implementation library part), originally from
<https://github.com/relan/exfat> (GPL-2.0+), used by `partclone.exfat`
to walk the exFAT allocation bitmap read-only.

## Provenance and vintage

- imported in 2015 (`6a80c5a "add exfat"`), last bulk update from
  upstream in 2017 (`b8786b3 "update exfat"`, ~v1.2.x era; `version.h`
  still reports 1.1.0)
- upstream layout was flattened: `libexfat/*.c` + `os_linux.c` live
  directly in this directory
- upstream is in maintenance mode (v1.4.0, 2023-03; mostly CI commits
  since) and has since restructured to a `libexfat/` subdirectory with
  CMake, so future syncs are manual cherry-picks, not drop-in replaces

## Local divergences

Intentional changes on top of the vendored copy (keep this list
up to date when touching this directory):

1. `d080703` (2016) – use-after-free fix in `node.c` (Clang Static
   Analyzer); may have been superseded by the 2017 bulk update
2. `f769387` (2026-10) – clone the last two clusters of a volume
   (issue #313): cluster numbering fix in `cluster.c`/`node.c`,
   aligned with current upstream behaviour
3. `--use-backup-boot` support (issue #150, read-only fallback to the
   backup boot region at sector 12):
   - `verify_vbr_checksum()` gained a `boot_offset` parameter
     (`0` = upstream behaviour)
   - `exfat_mount()` was renamed to `static exfat_mount_region(…,
     boot_offset)`; the new `exfat_mount()` wrapper passes `0`, so the
     public API and the default path are unchanged
   - new additive `exfat_mount_use_backup()` behind the
     "partclone extensions" fence at the end of `mount.c`
   - the fallback policy (when to retry, `--use-backup-boot`) lives in
     `src/exfatclone.c`, not in the library

## Maintenance rules

- keep changes **minimal and additive**: prefer new functions over
  edits to existing ones; never reorder or "clean up" upstream code
  here (noise makes future syncs harder)
- fence partclone-specific code with the
  `/* partclone extensions (see src/exfat/readme.md) */` marker
- when changing this directory, update the divergence list above
- regression tests: `tests/use_backup_boot.test` (backup boot sector
  fallback) and `tests/exfat*.test` (general behaviour)
