# Partclone TODO

## imgfuse: expose a full virtual block device (single loop-mountable file)

Motivated by #188 (open/mount an image to extract files without a
full restore). `--restore_raw_file` already covers the "materialise a
sparse raw file" workflow (restore skips unused blocks via `lseek`,
src/partclone.c:2277, and `ftruncate`s the tail, src/main.c:924); what
is still missing is zero-restore random access to an existing image.

### Background (2026-12-16 discussion)

The team is working through the backlog at roughly one issue a day,
and imgfuse came up as a candidate for a rework — possibly under a
new name, since the interesting question is whether an image's
partition can be mounted directly (zero-restore file access). Notes
from the discussion:

- Historical performance was poor, which is why it was never
  expected to be used for real. Performance is therefore a
  first-class deliverable of the rework: measure it, don't just
  restructure it. The O(n) used-block scan per read is the prime
  suspect.
- Expectation is explicitly exploratory — curiosity, not a
  production requirement — so this is a ledger item to pay back
  slowly ("先記帳/todo 之後在慢慢還"); the speed question is also
  earmarked for AI-assisted investigation (this section is the
  brief).
- Scope update (same-day follow-up): the target input is
  Clonezilla-realistic — compressed (`-z`) and split (`.000`,
  `.001`, …) images, not just plain uncompressed single files —
  with a new mandate, "盡可能優先選用高效能方式": prefer the faster
  option wherever there is a choice (see design pt 9 and the
  Phase 0 gate).

Current state: `partclone.imgfuse` (src/fuseimg.c, built with
`--enable-fuse`, fuse3) exposes each contiguous run of used blocks as
a separate file named by its hex offset (built for Clonezilla bt
mode), not a loop-mountable image of the whole device. It also has
O(n) used-block counting per read (src/fuseimg.c:87-90) and several
commented-out error checks (src/fuseimg.c:309-311, 318-322).

### Goal

The Clonezilla-realistic case (compressed + split) is the target:

    partclone.imgfuse sda1.ext4-ptcl-img.gz.000 /mnt/vbd
    mount -o loop /mnt/vbd/sda1.ext4-ptcl-img.gz /mnt/fs

The mount point exposes exactly one read-only regular file, size =
`fs_info.device_size` — named after the source image's basename
(for split volumes: volume 0's name with the trailing `.NNN`
stripped):

- used blocks: served from the image data stream
- unused blocks: zero-filled (holes)
- opens with O_WRONLY/O_RDWR fail with `-EACCES`; no write handlers

The read path is a three-layer mapping — each layer replacing what
Clonezilla does at restore time with `cat` + decompressor +
partclone:

    device offset
      → partclone-stream offset     (bitmap + prefix-sum, pts 1-3)
      → compressed-stream offset    (per-format index, pt 8)
      → (volume fd, local offset)   (volume table, pt 7)

Clonezilla compresses first and splits second, so the slices are
slices of the compressed stream and volume routing is the
outermost (physical) layer.

Header/bitmap loading is reused unchanged: `load_image_desc` already
dispatches v1/v2 (src/partclone.c:1254,1285) and `load_image_bitmap`
handles bit/byte modes, BM_NONE, and the legacy big-endian layout
(src/partclone.c:1843-1866). 64-bit `off_t` is already guaranteed
(`AC_SYS_LARGEFILE`, configure.ac:21).

### Design

1. **Used-block ordinal index** (replaces the per-read O(n) loop):
   after `load_image_bitmap`, build a chunked prefix-sum table —
   `uint64_t used_before[ceil(totalblock/4096)]` giving the number of
   used blocks before each 4096-block chunk (~4 MB for a 2^31-block
   device). `ordinal(b) = used_before[b>>12] + popcount` over bitmap
   words from the chunk start to `b`. All state is const after init.
2. **Stream position** for used-block ordinal `u` (same formula as
   today, src/fuseimg.c:92-95):
   `baseseek + u*block_size + (blocks_per_checksum ? (u / blocks_per_checksum)*checksum_size : 0)`
   — v1 images have `blocks_per_checksum == 0` and work as a special
   case.
3. **read() segmentation**: clamp `offset+size` to `device_size`
   (short read at EOF, 0 past it); walk the request in segments of
   uniform block state — hole segments are `memset` to zero, used
   segments are one `pread` each, split at checksum boundaries (a
   checksum is interleaved every `blocks_per_checksum` used blocks,
   so a used run is not contiguous past a boundary). The tail beyond
   the last full block (device_size not a multiple of block_size,
   e.g. NTFS) is served from the zero-padded remainder and never
   past `device_size`.
4. **Thread safety**: libfuse3 runs a multithreaded loop by default;
   keep handlers stateless (globals const after init, `pread` instead
   of `read`, no logging from handlers).
5. **Legacy bt view**: keep today's per-run file listing behind
   `--bt-files` (default off) until Clonezilla usage is confirmed
   (see open questions).
6. **Error handling**: restore the commented-out checks for
   `open()`, `pc_alloc_bitmap()` and `load_image_desc()` failures;
   sniff gzip/xz/zstd/bzip2/lzo magic before parsing to select the
   stream backend (pt 8), with a targeted "unsupported compression
   format" error for anything else.
7. **Split-volume stream (Clonezilla slices)**: partclone core has
   no split logic at all — slicing is done by Clonezilla on the
   *compressed* stream (`*-ptcl-img.gz.000`, `.001`, …) and restore
   reads a `cat` of them. imgfuse therefore needs its own volume
   layer: at init, open volume 0, probe the consecutive numbering
   while it lasts, and build a cumulative-offset table; a stream
   offset then resolves to (fd, local offset). A single unsplit
   file is the n=1 case of the same table.
8. **Compressed stream backends (Clonezilla `-z` images)**: the
   compression wraps the whole partclone stream, so random access
   needs a per-format index, built once by a sequential pass at
   mount time and persisted so later mounts skip it:
   - gzip (the common case): zran-style checkpoint index — record
     decompressor state at flushed deflate boundaries every ~1-4 MiB
     of output (zlib's zran.c approach; ratarmount is the
     precedent); a read decompresses forward from the nearest
     checkpoint.
   - xz / zstd: use the native block / seekable index when the file
     has one; single-block streams fall back to checkpoint scanning.
   - bzip2 / lzo / lrzip: decompress-once-to-sparse-cache fallback
     or a clear error (decide in Phase 2).
   - on top of any backend, a read-through LRU cache of decompressed
     ranges: fs metadata hot spots get re-read, and cached ranges
     turn repeat seeks into a memcpy.
   v1-era Clonezilla gzip images ride the same path.
9. **Performance-first choices** (mandate: wherever there is a
   choice, take the faster option):
   - factor the mapping into a small C library with a stream-backend
     interface (plain multi-volume fd set / gzip-zran / xz-blocks /
     zstd-seekable / cache file) so backends and frontends compose;
   - zero-copy used-segment reads via `fuse_buf` + `FUSE_BUF_IS_FD`
     for uncompressed data instead of read-then-copy;
   - raise `max_read` (default 128 KiB → 1 MiB) and stay in buffered
     mode so kernel page cache and readahead absorb repeat metadata
     reads;
   - decompress in checkpoint-granularity chunks, never per-4 KiB
     request;
   - keep handlers stateless and lock-free (pt 4) so the
     multithreaded fuse loop scales;
   - evaluate frontends beyond FUSE+loop: NBD (one less stacking
     layer, mounts /dev/nbdX directly) and ublk (kernel ≥ 6.x,
     io_uring-based, zero-copy) — pick per the Phase 0 numbers.

### Steps

Phase 0 — nbdkit prototype and perf gate (one day, before touching
src/fuseimg.c; answers "is this worth building at all"):

1. Throwaway prototype, no partclone changes: `nbdkit file
   file=img.gz --filter=gzip [--filter=cache]` already proves
   random access over a compressed stream; add a small nbdkit C
   filter (or inline `nbdkit cc` plugin that also absorbs the
   decompression) implementing the header/bitmap parse, prefix-sum
   ordinal and read segmentation on the decompressed stream, and
   export a loop-mountable /dev/nbdX.
2. Measure, for uncompressed and gzip inputs: `dd` sequential
   throughput, `tar` extraction and read-only fsck through the
   mount, against `--restore_raw_file` + plain reads as the
   baseline — this retires (or confirms) the "too slow to use"
   reputation with numbers.
3. Decision gate: if the numbers are hopeless, stop here — a valid
   outcome for an exploratory item; if FUSE+loop rather than the
   mapping is the bottleneck, plan the NBD/ublk frontend (pt 9)
   for the real implementation.

Phase 1 — FUSE rework, uncompressed single volume:

4. Restructure src/fuseimg.c per the design above (new `getattr`/
   `readdir`/`open`/`read`; delete `pathtoblock`/`get_file_size`/
   `read_block_data`/`read_blocks_data` from the default path, keep
   them for `--bt-files`).
5. Wire `-o` FUSE option passthrough (verify the argv swap at
   src/fuseimg.c:288-291 still allows e.g. `-o allow_other`).
6. Add docs/partclone.imgfuse.xml (no manpage exists today) and hook
   it into the docs build; mention the mount workflow in README.
7. Extend tests/imgfuse.test (already in CI via
   .github/workflows/manual-on-host.yml:31-33).

Phase 2 — Clonezilla realism (split volumes + compression):

8. Introduce the stream-backend interface and the volume table
   (pts 7-8); the plain single file becomes the n=1 / plain-fd
   case of it.
9. Implement the gzip zran checkpoint index (xz/zstd where a native
   index exists), the read-through cache and index persistence;
   decide the bzip2/lzo/lrzip story (sparse-cache fallback vs
   error).
10. Extend tests with Clonezilla-style images (see Tests).

Phase 3 — optional, driven by the Phase 0 numbers:

11. NBD/ublk frontend if FUSE+loop is the bottleneck; `statfs`
    filler; `max_read` and cache-size tuning.

### Tests

- Restructure so a default-checksum (crc32) case always runs — today
  the whole test is skipped when xxhash is unavailable
  (tests/imgfuse.test:23).
- Byte-identical check: `cmp` the original raw file against the
  virtual block file (covers hole zero-fill, checksum seek math and
  EOF clamping in one shot).
- `mount -o loop` (or `losetup -f --show`) the virtual file, run
  read-only fsck, extract a file and `diff` it (root; CI already
  runs the test under sudo).
- Checksum variants: crc32 plus the existing XXH64/XXH128 `-k 17`
  cases.
- Clonezilla-style compressed images: `$ptlfs -c -s $raw -O - |
  gzip > $img.gz` (plus zstd/xz when the tools exist) — same
  byte-identical `cmp` and loop-mount checks as the plain case.
- Split volumes: `split -b 4M` over both a plain and a compressed
  image; `cmp` and mount from volume `.000`.
- Index persistence: a second mount of the same compressed image
  reuses the stored index (assert it exists and mount setup time
  drops).
- Optional: v1 (pre-0.3.0) image, if a sample can be produced.

### Open questions

- Does Clonezilla's bt mode actually use the per-run listing?
  Confirm with Steven Shiau before dropping `--bt-files`.
- Naming: if the virtual-block-device view becomes the default,
  `imgfuse` may no longer be the right name (the tool would expose a
  mountable view of the source device, not just "fuse over an
  image"). Check Clonezilla/downstream usage before renaming; keep
  the old binary name as a compatibility alias if renamed.
- Add a `statfs` filler so `df` on the mount behaves (nice-to-have).
- Performance targets: set a numeric gate before Phase 0 (e.g. "tar
  extraction within Nx of `--restore_raw_file`"); `max_read`, cache
  sizing and the NBD/ublk frontend choice all hang off those
  numbers.
- Compression coverage: which formats must random-access (gzip at
  least — the most common Clonezilla choice), and which get the
  decompress-to-sparse-cache fallback vs a hard error?
- Index persistence: where to store the zran index (next to the
  image vs a user cache dir) and in what format — reuse
  ratarmount's format if practical?
- xz/zstd single-block streams have no native index — checkpoint
  scan like gzip, or cache mode?
