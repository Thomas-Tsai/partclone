# Partclone TODO

## Thread-safety: unsynchronised progress counters (found via TSan, #199 work)

`thread_update_pui()` (main.c) reads `copied`, `block_id` and `done`
from a separate thread while the main thread writes them in the
clone/restore data loops, without any synchronisation:

- `copied`: written at main.c:1148 (`copied += blocks_read`), read at
  main.c:1335 (`update_pui(&prog, copied, ...)`)
- `block_id`: written at main.c:1249, read at main.c:1335
- `done`: written at main.c:1282, read at main.c:1333 (`while (!done)`)

ThreadSanitizer reports all three as data races (they predate the
ncurses resize work and were observed while stress-testing #199 on
`fix/ncurses-terminal-resize`; the ncurses races themselves are fixed
by `ncurses_lock`).

In practice the torn-read risk is low on x86-64 (aligned 64-bit
loads/stores are not torn), but it is technically UB, and 32-bit
builds (or weaker memory models) can observe torn `unsigned long long`
values.

Suggested fix: C11 atomics (`_Atomic unsigned long long` for
`copied`/`block_id`, `_Atomic int` or a flag for `done`) in main.c,
plus a review of the neighbouring `json_status_update()` reads.
