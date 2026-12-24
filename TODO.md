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
- Direction update (2026-12-23): Phase 0 is now ublk-first — build
  a ublk frontend and benchmark it head-to-head ("PK") against
  allvpv/partclone-nbd (the existing NBD implementation; see the
  prior-art notes in Phase 0). The old imgfuse is excluded from
  any comparison: it is a block-run browser that cannot run the
  tar/fsck workload at all, and its slowness is a known O(n)-scan
  bug, not an architectural property.
- Gate result (2026-12-23): Phase 0 executed and the gate passed —
  ublk is the chosen frontend. End-to-end (partclone image → ublk
  device) reaches 95% of the plain-loop ceiling on 4K random reads
  and ~2.75× allvpv NBD IOPS; attach is 0.06 s vs 2.02 s
  `--restore_raw_file` with no temp copy. Numbers, caveats and
  libublksrv gotchas: image-mount-PHASE0_RESULTS.md.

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
5. **Legacy bt view**: decision 2026-12-23 — the per-run file
   listing *is* imgfuse's product view (bittorrent block delivery);
   it stays the default with no gate flag. The image-mount job
   belongs to the ublk frontend (steps 4-5).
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
      io_uring-based, zero-copy) — picked per the Phase 0 numbers
      (2026-12-23): ublk, with FUSE+loop kept as the portable
      fallback.

### Steps

Phase 0 — ublk-vs-NBD experiment and perf gate (revised 2026-12-23
to ublk-first; before touching src/fuseimg.c; answers "is this
worth building at all" and "which frontend"):

Prior art (investigated 2026-12-23):

- allvpv/partclone-nbd (2015-16, MIT, dormant since 2021-02): NBD
  export of uncompressed single-file v1/v2 images; already
  implements the prefix-sum cache, checksum offset math and the
  NTFS tail; stateful single-threaded design; duplicate header
  parser (will drift from partclone core). Used by Rescuezilla
  Image Explorer (their PR#4, 2021). No compression, no split
  volumes — our target scope is exactly the missing part.
- tjjh89017/partclone-nbd (2021, LGPL, WIP skeleton): nbdkit-filter
  approach, one 6 KB file; not usable as-is but independently
  validates the Phase 0 filter design.
- nazdridoy/partclone-nbd-git (2025, AUR): packaging of allvpv's —
  evidence of ongoing downstream use.

Experiment:

1. NBD side of the PK costs zero code: build
   allvpv/partclone-nbd unchanged.
2. Build a ublk daemon against libublksrv (build from source; not
   packaged in Debian trixie) with a clean stateless mapping core
   (prefix-sum ordinal, `pread`, checksum-boundary segmentation —
   design pts 1-3). The mapping core carries forward into the real
   implementation, so the prototype is not throwaway. Dev kernel
   is 6.12 (ublk_drv present); zero-copy needs 6.15+, so ublk
   numbers here are a conservative lower bound.
3. PK matrix (same machine, cold page cache between runs,
   uncompressed single-file image):
   - transport only: ublksrv loop target vs `nbdkit file` on the
     raw file (isolates frontend overhead from mapping code);
   - end-to-end: our ublk partclone daemon vs allvpv
     partclone-nbd on the same partclone image;
   - ceiling: plain loop on the raw file;
   - baseline: `--restore_raw_file` + loop (cold, restore time
     included).
   Workload: `dd` sequential, `tar` extraction, read-only fsck,
   random 4K (fio if available).
4. Decision gate: pick the product frontend from the numbers
   (ublk vs NBD vs FUSE+loop); if end-to-end is hopeless against
   the raw-loop ceiling, stop — a valid outcome for an exploratory
   item.
5. Compressed case (follow-up, still required — no prior art
   covers random access over a compressed partclone stream):
   `nbdkit file file=img.gz --filter=gzip` plus a small nbdkit
   filter implementing header/bitmap parse, prefix-sum ordinal and
   read segmentation on the decompressed stream.

Result (2026-12-23): gate passed; frontend = ublk. Prototype
`pc_ublk` (mapping core, ~600 lines) verified byte-identical
against `partclone.restore` output for the crc32 (4/256) and XXH64
(8/17) checksum layouts — mixed 4K..1M read sizes, misaligned
offsets, whole 2 GiB — then benchmarked on a 2 GiB ext4 image
(371 MiB partclone, cold cache per workload):

- end-to-end vs ceiling: 91.0k vs 95.4k IOPS on 4K randread qd32
  (95% of plain loop); sequential workloads tied with the ceiling
  (tar 0.45 s both, dd 2.0 vs 2.2 GB/s);
- vs allvpv partclone-nbd: 2.75× IOPS (91.0k vs 33.1k) and 3.6×
  sequential bandwidth (5665 vs 1569 MiB/s);
- attach 0.06 s including full image parse + index build, vs
  2.02 s `--restore_raw_file`, and no 2 GiB temp copy;
- transport-only references bracket it: ublk loop target 55.8k
  (direct IO — page-cache serving of images that fit in RAM is
  the end-to-end advantage), plain losetup 95.4k (buffered
  ceiling).

Steps 1-4 done; step 5 (compressed) still open. Full record with
caveats and gotchas: image-mount-PHASE0_RESULTS.md.

Phase 1 — frontend rework, uncompressed single volume. Gate
decision 2026-12-23: ublk is the product frontend; FUSE becomes
the portable fallback (no ublk / no-privilege environments) and
keeps its rework below:

4. DONE 2026-12-23. Fold the verified mapping core out of the Phase 0
   prototype (pc_ublk.c: `pc_map_init`/`pc_read` — prefix-sum ordinal,
   `pread`, checksum-boundary segmentation, hole zero-fill) into
   src/ as the mapping library of design pt 9, reusing partclone
   core's `load_image_desc`/`load_image_bitmap` instead of a
   duplicate header parser (the allvpv lesson).
   → src/pcmap.{c,h} (`pc_map_open`/`pc_map_read`/`pc_map_close`,
   4KiB-chunk prefix-sum index, PART_BITS_PER_LONG-portable popcount).
   Caveat: partclone.h/bitmap.h/torrent_helper.h carry no include
   guards — consumers must include them exactly once (pcmap.h pulls
   them in; pcmap.c/ublkimg.c include pcmap.h only). Self-test
   (`partclone.ublkimg -T`) byte-compares the virtual device against
   the reference raw for both crc32 and XXH64 images: 2 GiB, 0
   mismatches.
5. DONE 2026-12-23 (root ublk attach verified). Ship the read-only
   ublk frontend binary on top of it (lib embedded rather than the
   stock ublk CLI — attach 0.06 s vs 0.34 s; naming per the open
   question below).
   → src/ublkimg.c builds `partclone.ublkimg` behind
   `--enable-ublk` (also set by `--enable-all`), PKG_CHECK_MODULES
   ublksrv; `-q/-b/-d` tune queues/buf/dev-id, `-T` runs the
   self-test, one-line image summary on stderr, `/dev/ublkbN` on
   stdout, SIGTERM/SIGINT stop, run dir auto-created 01777.
   Root round (crc32 4/256 + XXH64 8/17 images, both 2 GiB):
   cmp vs source raw PASS, read-only mount OK, fsck clean (used
   blocks match header), tar full read OK, SIGTERM detach clean.
   Perf sanity 4K randread qd32 direct: 87.9k IOPS (prototype
   91.0k, loop ceiling 95.4k).
   One-shot CLI (2026-12-23): `partclone.ublkimg [--detach] IMAGE
   [MOUNTPOINT]` — with MOUNTPOINT the tool attaches, mounts
   read-only via /bin/mount (libmount probes the fs type), serves
   in the foreground and unmounts + detaches on SIGINT/SIGTERM
   (umount2, EBUSY → MNT_DETACH lazy); a missing mountpoint is
   auto-created; mount failure detaches and exits non-zero leaving
   nothing behind. `--detach` daemonizes after ctrl_add_dev (the
   child owns start_dev), the parent reports device + mountpoint +
   pid once the mount is up and exits; stop with kill -TERM <pid>
   (a lazily-unmounted busy mount delays daemon exit until the
   last holder closes — lazy semantics, observed and fine). Bare
   IMAGE form unchanged (attach only). Verified: foreground
   mount/read/SIGINT cycle, --detach round, EBUSY lazy unmount,
   mount-fail path (file as mountpoint), bare-IMAGE cmp — all
   clean. Regression fixed same day (27fec11): the bounded queue
   join also ran on the serving path, so the daemon _exit(0)'d 3 s
   after mounting (bench rounds never caught it — they all finished
   within the 3 s window; a real 118 GiB NTFS image did); joins now
   block indefinitely while serving and only time out after
   STOP_DEV (g_stopping). Interactive polish (7ab9128), confirmed on
   the real 118 GiB NTFS image: on a tty, Esc or 'q' stops like
   SIGINT (light raw mode, settings restored on exit) and an
   external unmount of the mountpoint auto-stops the daemon as FUSE
   mounts do — the old build kept serving after a manual umount and
   held the terminal. Second fix round (same day): `g_done` was set
   at the io_handler `out:` label, which the SUCCESS path
   fall-through reaches at mount time, so the watcher exited
   instantly and umount detection never fired (the interactive
   rounds still worked because Esc→SIGINT does not depend on the
   watcher); `g_done` now flips only in main() after io_handler
   returns, and EOF stdin paces the watcher instead of spinning.
   Added `-t/--fstype` (always read-only, no -o): with a mountpoint,
   pass the type to mount(8) instead of probing — `-t ntfs-3g`
   forces the FUSE driver, `-t ntfs3` the kernel one (verified both,
   plus auto-probe, on a 64 MiB NTFS image; FUSE mounts work
   end-to-end incl. umount auto-exit). Attach-only mode (--detach,
   no mountpoint) stays the "standard mount yourself" path.
   Static linking works with `--enable-static-linking`: libublksrv.a
   embeds C++ (nlohmann/json), so `src/Makefile.am` adds
   `-lstdc++ -lm` to ublkimg's LDADD under ENABLE_STATIC; stripped
   binary is ~8 MB and self-contained.
   Release readiness (9e78382..): libublksrv is not packaged in
   Debian/Ubuntu, so `src/ublksrv/` now vendors libublksrv v1.10
   verbatim (GPL-2/MIT dual license, see its MAINTENANCE.md);
   configure prefers a system pkg-config libublksrv and falls back
   to the bundled copy (--disable-ublk-vendor opts out), so a
   release tarball builds partclone.ublkimg with only liburing-dev
   as an extra dependency. Fresh-tarball verification exposed and
   fixed pre-existing dist rot: torrent_helper.h/.c were never
   distributed and torrent_helper.o had no build rule (the tree
   relied on a committed prebuilt object), and EXTRA_DIST still
   listed the removed debian/ directory and a nonexistent
   m4/ChangeLog.
   Note: libublksrv 1.10's ublksrv.pc lacks `-I${includedir}` /
   `-L${libdir}` — fixed in the experiment prefix
   (/tmp/opencode/partclone-ublk-exp/ublksrv-inst); an upstream
   install may need the same one-line fix.
6. DONE 2026-12-23 (scope redefined same day: the image-mount view
   is ublk's job — step 5; imgfuse keeps the bittorrent per-run
   view as its one and only view, no `--bt-files` flag, and the
   rework is performance + hardening only). Rewire imgfuse onto the
   shared mapping core: init calls `pc_map_open` (loader flow,
   error checks and the prefix-sum index in one place), the
   O(totalblock) per-block ordinal scan and per-4-KiB preads of
   `read_block_data`/`read_blocks_data` are replaced by a single
   `pc_map_read()` call, the active `printf` left the read handler
   (FUSE loop is multithreaded), and the `open()` failure check is
   restored. `read_block_data` is gone;
   `pathtoblock`/`get_file_size`/`read_blocks_data` keep the bt
   view unchanged.
   Regression (old vs new binary over bench.pc): 6 run files,
   `diff -r` byte-identical, listing and sizes identical, `-o ro`
   mount serves identical bytes. Perf on the 317 MB run tail at the
   same offset (page cache fair to both): 111 MB/s → 1.6 GB/s
   (~14× on this 2 GiB image; the old path is O(blocks²) so the gap
   widens with image size), full-run read 1.7 GB/s. Optional
   fuse_buf zero-copy / `max_read` raise (design pt 9) deferred
   until measured need.
7. DONE 2026-12-23. `-o` passthrough verified: options placed
   before the positional args (`partclone.imgfuse -o ro IMAGE
   /mnt/pt`) reach fuse_main through the argv swap — mount came up
   ro and served content identical to the default mount. No code
   change needed.
8. DONE 2026-12-23. New manpages docs/partclone.ublkimg.8 (one-shot
   CLI, --detach, signals, the journal-SB note below, self-test)
   and docs/partclone.imgfuse.8 (bt run view, FUSE option
   passthrough), wired into docs/Makefile.am behind ENABLE_UBLK /
   ENABLE_FUSE; README.md lists both tools with usage snippets.
9. DONE 2026-12-23. tests/imgfuse.test extended (CI:
   manual-on-host.yml `fuse Test`, run under sudo):
   - every imgfuse mount now byte-verifies its run files against
     the source raw (`_check_runs`); a default-checksum (crc32)
     clone+mount round added before the xxhash rounds;
   - two ublk rounds per test run, guarded on /dev/ublk-control:
     attach-only `--detach` + cmp device vs raw (byte-exact mapping
     regression), and one-shot mount + `tar` full read + cleanup
     verification (device, mount and daemon all gone);
   - two findings baked into the tooling: (1) after mounting a fs
     read-only, jbd2 updates the journal superblock in the block
     device page cache while the write itself fails on the
     read-only device — a device cmp taken post-mount false-fails on
     that one block (standard Linux ro-mount behavior, loop devices
     alike; image untouched), so the cmp runs before mounting and
     the behavior is documented in the manpage NOTES; (2) with no IO
     in flight a libublksrv queue thread can linger in
     io_uring_enter for up to UBLKSRV_IO_IDLE_SECS (20 s) after
     STOP_DEV — partclone.ublkimg now bounds the queue joins at 3 s
     and exits (STOP_DEV already froze+deleted the device), and
     unmounting in the signal handler always uses umount2
     MNT_DETACH (read-only device ⇒ nothing to flush, and it cannot
     block on the fs's failed-journal-write retry loops); the test
     verifies daemon liveness via /proc/<pid>/cmdline (kill -0 can
     hit a recycled pid).
8. Add docs (no imgfuse manpage exists today) and hook it into
   the docs build; mention the mount workflow in README.
9. Extend tests/imgfuse.test (already in CI via
   .github/workflows/manual-on-host.yml:31-33) with ublk cases:
   start the daemon over the image, cmp raw vs the ublk device,
   loop-mount + fsck + extract (CI already runs tests under
   sudo).

Phase 2 — Clonezilla realism (split volumes + compression):

10. Introduce the stream-backend interface and the volume table
    (pts 7-8); the plain single file becomes the n=1 / plain-fd
    case of it.
11. Implement the gzip zran checkpoint index (xz/zstd where a native
    index exists), the read-through cache and index persistence;
    decide the bzip2/lzo/lrzip story (sparse-cache fallback vs
    error).
12. Extend tests with Clonezilla-style images (see Tests).

Phase 3 — optional, shrunk by the Phase 0 outcome (frontend
picked; what remains is tuning):

13. ublk zero-copy once 6.15+ is a valid target (the Phase 0
    numbers are a conservative lower bound); `statfs` filler;
    FUSE fallback tuning (`max_read`, cache sizes).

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
- ublk frontend: start the daemon over the image and `cmp` the raw
  against the ublk device (the Phase 0 live gate), then loop-mount
  it for fsck/extract (sudo; same CI root run covers it).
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
  numbers. (Frontend answered 2026-12-23: ublk, at 95% of the loop
  ceiling on 4K randread — image-mount-PHASE0_RESULTS.md; the
  remaining knob is FUSE-fallback tuning.)
- Compression coverage: which formats must random-access (gzip at
  least — the most common Clonezilla choice), and which get the
  decompress-to-sparse-cache fallback vs a hard error?
- Index persistence: where to store the zran index (next to the
  image vs a user cache dir) and in what format — reuse
  ratarmount's format if practical?
- xz/zstd single-block streams have no native index — checkpoint
  scan like gzip, or cache mode?
- Rescuezilla's Image Explorer drives allvpv/partclone-nbd's CLI
  and output behaviour — coordinate with them before absorbing or
  replacing that interface.
