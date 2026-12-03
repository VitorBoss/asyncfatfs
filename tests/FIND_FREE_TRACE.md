# Debug-only bitmap/cache event trace

The later [w+ and bitmap-scan optimization](EXFAT_WPLUS_BITMAP_SCAN.md) resolves
the mode mismatch investigated below. Searches now acquire the bitmap page once
per bounded page-local scan; use search/range counters for candidate counts,
not the reduced number of bitmap cache accesses.

This extends `FIND_FREE_DIAGNOSTIC.md`. The new trace intentionally uses extra
debug RAM; the earlier no-extra-RAM requirement does not apply to this study.
All state, hooks, public types and output remain behind `AFATFS_DEBUG`.

After each write pass and its fsync the benchmark prints:

- `Find-free bitmap pass`: bitmap hits, miss attempts, retries while a bitmap
  read is already pending, bitmap evictions, accepted writes, completed writes
  and failed callbacks. Bitmap accesses/writes are counted while an exFAT
  allocation search is pending; eviction counts cover the whole pass.
- `Bitmap last eviction before 3 MiB`: physical bitmap sector and the physical
  sector requested in its place, even if eviction happened in an earlier request.
- Ordered `Find-free event` records for the request starting at 3 MiB: bitmap
  accesses/evictions and accepted/completed/failed writes while find_free is
  pending. Writes already in the cache's WRITING state at capture start are
  listed separately. Direct journal writes are included when journaling is on.
- `Find-free dropped events`: explicit overflow count. Zero means no event was
  discarded. Consecutive identical events are coalesced using `repeat`.

Sector numbers are absolute physical LBAs, not file offsets. `replaced_by`
identifies the request that reused a bitmap cache slot. Regions are `bitmap`,
`fat`, `heap` or `reserved`, with `journal` for direct journal I/O. `heap` is not
a claim that a sector contains payload: directory sectors also live there.

Misses count cache-access attempts, not physical reads. Pending retries are
separate from misses. Hits can include repeated bit checks on the same page.
Accepted writes are not durability acknowledgements; completion/failure records
are separate, and the existing persistence barriers are unchanged. Starts and
completions can fall in different phases, so their counters need not match.
The existing `observed_us` timings include debug sampling/logging overhead.

The event window is the 3-MiB request, while summary counters cover the pass;
this avoids dumping every sector of the entire benchmark. Event capacity is
128 records by default and can be overridden with
`AFATFS_FIND_TRACE_EVENT_CAPACITY` (1..65535, limited by its 16-bit counter).
No printing occurs in the library or inside the measured write loop.

Checks include journal-on/off trace counters, event coalescing, explicit
overflow, reset, capture boundaries, and a real write/remount workload comparing
I/O counts with tracing disabled/enabled. exfat_only, exfat_freefile and lfn_exfat
debug regressions passed. STM32 debug/release and XC16 compilation passed;
the release object audit checks that the trace state, APIs and strings are
absent and that production writable storage stays unchanged. Debug RAM/stack
limits are intentionally not enforced for this trace.

Evidence is under `tests/build/find-trace/`; run
`tests/run_find_free_diagnostic.ps1` for the trace and observational-query checks.

## Eviction reasons and cluster ranges

The extension under `tests/build/find-range/` preserves the complete cache
snapshot for the last bitmap eviction before the measured request, and for the
last eviction inside that request. It reports the victim slot, replacement LBA,
request flags, dirty count, flush state, eligible released-dirty count, and each
slot's state, lock, retention, discardable/bitmap tags, access age and write
timestamp. A matching normal file cursor supplies its offset, cluster and read/
write permissions. These are copies from eviction time, not a later cache query.

The reported preference reason distinguishes a discardable victim (outside the
metadata preference), absence of unlocked DIRTY/discardable data (the preference
is intentionally soft), or an unexpected bypass requiring further investigation.
WRITING and locked payload do not satisfy that DIRTY/unlocked condition.

The 3-MiB search header reports its initial hint/candidate, owning file position,
previous cluster and access mode, calls, successful bit checks, occupied/free
counts, pending/error returns and 256-check budget yields. It also reports first,
last, minimum and maximum checked clusters and heap geometry. Contiguous runs
with equal occupancy and bitmap LBA are grouped independently of cache-hit
events, including across poll-budget yields. Rechecking the last cluster
increments `checks` rather than inventing another distinct cluster.
`AFATFS_FIND_TRACE_RANGE_CAPACITY` defaults to 64 (override 1..65535). Unrecorded
range checks are reported explicitly; overall first/last/min/max and totals
continue updating even after range-log overflow.

Code inspection found an important mode mismatch: the STM32 benchmark opens
BENCH.DAT with `w+`, whereas `exfat_cursor_benchmark.c` uses `w`. The existing
exFAT payload-discard hint deliberately excludes handles with READ enabled.
The previous simulated improvement therefore does not establish equivalent
cache behavior for the hardware benchmark. This study records the permissions
to verify that explanation on-device; it does not change the mode or policy.
The actual cluster interval responsible for the device's 1050 accesses still
requires the next device log and is not inferred from synthetic test numbers.

Tests cover a 1050-check synthetic range, range/event overflow, copied eviction
snapshot lifetime, and unchanged real filesystem I/O with tracing on/off for
both `w` and `w+` and both journal settings. All additional state and hooks are
debug-only and all printing remains after the pass.

`run_exfat_cursor.ps1 -UpdateHandle` reproduces the hardware benchmark's access
mode in the 4-MiB fixture. With journal off, `w+` produces 26 target polls and
3125 reads instead of the write-only workload's 14 polls and 55 reads; writes
stay at 11276. The new diagnostics preserve these figures before/after in both
journal settings. This confirms that the previous write-only measurements did
not cover the hardware benchmark's cache policy. It does not establish the
specific on-device occupied-cluster interval; that is supplied by the new log.
