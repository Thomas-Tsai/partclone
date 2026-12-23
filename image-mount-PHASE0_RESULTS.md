# Phase 0 results — image mount: ublk vs NBD (2026-12-23)

Answers the Phase 0 gate in `TODO.md` ("is this worth building at all",
"which frontend"): **yes — build the ublk frontend**. End-to-end
(partclone image → block device) reaches 95% of the plain-loop ceiling on
4K random reads and ~2.75× NBD on the mapping-heavy workloads; device
attach is ~33× faster than `--restore_raw_file` and needs no temp copy.

Experiment plan and gate criteria: `TODO.md` "Phase 0 — ublk-vs-NBD
experiment and perf gate (revised 2026-12-23 to ublk-first)".

## Environment

- debian-lab, VMware VM, kernel 6.12.118+deb13-amd64, 32 vCPU
- partclone 0.3.56-35-gf314dec (local build)
- libublksrv/ublk v1.10 (1102c14, 2026-12-20, built from source — not in
  Debian trixie), installed to `<expdir>/ublksrv-inst`
- allvpv/partclone-nbd @ 7bb76d5 (2021-02-06), built unchanged
- Test data: 2 GiB ext4 (mkfs + 418 MiB mixed content) → uncompressed
  single-volume partclone image, 371 MiB (`bench.pc`, crc32 every 256 ×
  4 KiB blocks) plus an XXH64 variant (`bench-xxh.pc`, checksum size 8,
  every 17 blocks). Page cache dropped before every workload.

## Prototype: `pc_ublk` (mapping core carried into Phase 1)

`<expdir>/pc_ublk.c`, ~600 lines, read-only ublk daemon: v2 header parse
+ validation (magic / version / endian / feature_size / header crc32),
BIT-mode bitmap load, chunked prefix-sum used-block ordinal, checksum-
boundary segmentation, zero-fill holes, `pread` from the image; writes
fail with EIO. 4 queues × depth 128, 512 KiB max IO buf.

Correctness verified two ways before benchmarking:

- self-test `pc_test -T <image> <reference_raw>`: streams the virtual
  device in mixed 4K..1M chunks with up to 18-byte misalignment and
  byte-compares against the `partclone.restore` reference: PASS, 0
  mismatched bytes over 2 GiB, for **both** checksum layouts (crc32 4/256
  and XXH64 8/17);
- live full-device `cmp` against the original raw through the started
  device: PASS (ublk-pc 1.70 s, nbd-allvpv 1.55 s).

## Timings (bench.sh, cold cache per workload, seconds)

Workloads: tar -cf over read-only mount; dd whole-device (buffered);
e2fsck -fn; plus one-time restore baseline.

| case                     | tar  | dd (GB/s) | fsck | note |
|--------------------------|------|-----------|------|------|
| **ublk-pc (ours)**       | 0.45 | 2.0       | 0.02 | end-to-end |
| nbd-allvpv               | 0.49 | 1.8       | 0.02 | end-to-end |
| ublk-loop (ref)          | 0.45 | 1.9       | 0.02 | stock loop target, direct IO |
| nbd-nbdkit (ref)         | 0.55 | 1.6       | 0.02 | nbdkit file + nbd-client |
| loop (ceiling)           | 0.45 | 2.2       | 0.02 | losetup on raw |
| restored-loop (baseline) | 0.40 | 2.2       | 0.02 | after 2.02 s restore |

Sequential workloads at this device size barely separate the contenders
(disk bandwidth dominates); fsck is metadata-bound (0.02 s everywhere).

## fio (fio2.sh, direct=1, 10 s windows) + attach time

| case             | 4K randread qd32    | 1M seqread qd8 | attach |
|------------------|---------------------|----------------|--------|
| loop (ceiling)   | 95.4k IOPS / 373 MiB/s | 10.3 GiB/s  | 0.02 s |
| **ublk-pc**      | **91.0k / 355 MiB/s**  | **5665 MiB/s** | **0.06 s** |
| ublk-loop (ref)  | 55.8k / 218 MiB/s      | 3995 MiB/s  | 0.34 s |
| nbd-allvpv       | 33.1k / 129 MiB/s      | 1569 MiB/s  | 0.17 s |
| restore (old way)| —                      | —           | 2.02 s + 2 GiB copy |

## Reading the numbers

- **Mapping layer cost is not measurable.** ublk-pc ≈ ublk-loop on every
  sequential workload and hits 95.4% of the loop ceiling on 4K random
  (91.0k vs 95.4k) — the prefix-sum ordinal, checksum-boundary
  segmentation and hole zero-fill disappear into the transport noise.
- **ublk ≫ NBD on random IO: 2.75× IOPS, 3.6× seq BW.** The NBD
  single-connection per-request round trip is the bottleneck; ublk's
  shared-memory io_uring ring removes it.
- **ublk-pc beats the direct-IO loop reference** (91k vs 55.8k): the
  image (371 MiB) sits in page cache after first touch, so repeat reads
  are memory-speed. Legit for read-only serving of images smaller than
  RAM; for images > RAM expect the cached advantage to shrink toward the
  direct-IO numbers (still ≫ NBD). The "95% of ceiling" comparison is
  the fair cached-vs-cached one (plain losetup is buffered too).
- **Attach 0.06 s vs restore 2.02 s (~33×)**, including full image parse
  + index build, and no 2 GiB temp file. The stock ublk CLI attaches in
  0.34 s because it pays process spawn; direct lib embedding (our path)
  is 5× faster. On real multi-GiB images the gap grows — restore copies
  everything, attach builds an index.
- Kernel 6.12 has no ublk zero-copy (needs 6.15+), so these are a
  conservative lower bound.

## Caveats

Single run per workload (no variance), 10 s fio windows, VMware virtual
disk, 2 GiB toy device; nbdkit missed this fio round (socket race in
fio2.sh, fixed after — its bench.sh timings above stand and show it
slower than allvpv on seq anyway). Numbers justify the frontend choice,
not production sizing.

## Gotchas worth remembering (found the hard way)

1. libublksrv needs its run dir (`$UBLKSRV_RUN_DIR`, default
   `/run/ublksrvd`) to **exist** before `ublksrv_dev_init` — it creates
   the per-dev pid file there and fails with ENOENT otherwise ("can't
   start daemon"). The stock `ublk` CLI doesn't create it either; our
   daemon mkdirs it (01777).
2. libublksrv logs errors to **syslog** (`ublk_err` → vsyslog), not
   stderr — on failure check `journalctl`. `ublk_dbg` is compiled out
   without DEBUG.
3. Don't hardcode errno in `error()` — our hardcoded EIO masked the real
   cause for a full debug round.
4. Rebuild daemons after every source edit: a stale `pc_ublk` binary
   produced a phantom "header crc mismatch" (the .c had been fixed after
   the last build).
5. fio's summary line is `read:` (no space before the colon) in current
   versions — grep accordingly.
6. `nbd-client` must not connect before the server socket exists (wait
   for it, don't just sleep).
7. A failed ublk start can leave a half-added device (char node
   `/dev/ublkcN` present, block node absent, state DEAD) — clean with
   `ublk del -n <id>` before retrying.

## Artifacts (volatile: /tmp/opencode/partclone-ublk-exp)

`pc_ublk.c` + `pc_ublk`/`pc_test` (prototype + self-test), `bench.sh`,
`fio2.sh`, `diag.sh`, `bench-dd.sh`, `results.txt`, `results-fio.txt`,
`bench.img`/`bench.pc`/`bench-xxh.pc` + restore references,
`partclone-nbd/` (allvpv build), `ublksrv/` + `ublksrv-inst/`
(libublksrv). The mapping core to carry forward lives in `pc_ublk.c`
(`pc_map_init`/`pc_read`); fold it into `src/` when the real frontend
lands so it stops depending on a tmpdir.

## Next

- Compressed-image random access follow-up per TODO.md Phase 0 step 5
  (nbdkit gzip filter as reference; no prior art covers random access
  over a compressed partclone stream).
- Phase 1: real partclone ublk frontend on top of the verified mapping
  core; split volumes + compression in scope; zero-copy once the target
  kernels have 6.15+.
