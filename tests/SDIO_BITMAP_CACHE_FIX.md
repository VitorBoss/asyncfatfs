# Write-throughput policy update

The earlier bitmap-residency preference below is superseded for writes.
Clean, unlocked and unretained metadata can now be reused immediately, even
while other data pages are dirty or in flight. Full-sector payload placement
uses the stable modulo window without routing around a clean bitmap slot.
This permits eight-sector DMA batches with eight cache pages; metadata may
be reread at each allocation boundary. Read-ahead still avoids speculative
bitmap replacement. Dirty/in-flight/retained/locked pages and metadata
ordering barriers retain their ownership and durability rules.

Regression coverage verifies seven dirty payload pages plus one clean bitmap
become an eight-page write, and that no slot becomes reusable before DMA ACK.
Validation: vector-cache regression and bitmap/allocator checks pass with
journal off/on. The real-filesystem SDIO mock benchmark passes with journal,
injected latency, byte verification, repeated mount, partial/RMW writes and
durable shutdown; release with VERBOSE alone also passes and contains no trace
text. The benchmark now records 488 eight-sector DMA writes in its 1 MB run,
in place of the former seven-sector steady-state batches. These are simulated
batch counts, not a prediction of physical-card throughput.

The previous implementation and its rationale are retained below as history.

# SDIO bitmap cache preference

## Current ownership after migration

The policy now lives in AsyncFatFS, in `lib/asyncfatfs_cache_write_io.inc` and
`lib/asyncfatfs_cache_read_io.inc`, enabled with `AFATFS_USE_VECTOR_IO=1`.
The SDIO integration compiles the original `lib/asyncfatfs.c` directly and
implements the buffer contract in `lib/sdcard.h`. Its cache implementation
fragments, cache unit test and source-rewriting generator have been removed;
the unit test belongs to AsyncFatFS as `tests/cache_vector_io.cpp`.

The migration preserves address-order placement, bounded background gathering,
timestamp-ordered write batches, durability barriers and asynchronous ownership.
Read-ahead additionally refuses to expand through a bitmap page. Existing
single-block backends remain supported with vector I/O disabled by default.
The pre-existing local `AFATFS_DEBUG` edit is preserved.

Migration validation:

- `tests/run_vector_io.ps1`: bitmap residency, dirty/in-flight ownership,
  ACK reuse, read-ahead destinations, busy/failure/invalid synchronous status,
  fragmented bitmap cursor and retained-page fallback passed.
- SDIO integration compiles the unmodified source, and passed exFAT 10 MB with
  128 KiB clusters, journal exFAT, release exFAT and release FAT32. It retains
  multiblock DMA, byte verification, partial updates and durable remounts.
  The 10 MB simulated distributions match the preceding corrected adapter;
  no throughput improvement from the ownership migration is claimed.
- STM32F446RE and STM32F745ZG SD/MMC benchmark firmware compiled and linked
  against core 2.9.0 with IRQ symbol checks; no firmware was flashed.
- Explicit legacy FAT/exFAT profiles and diagnostic journal off/on passed.
- ARM Cortex-M4/M7 object comparisons with the same vector configuration keep
  BSS at 13,656 bytes, the filesystem state at 5,600 bytes and cache storage at
  4,096 bytes. Representative compiler stack frames also match: cache access
  96 bytes, flush 128 bytes, poll 88 bytes. These are individual frames, not
  bounds on total application/interrupt stack usage.

## Original investigation

The SDIO build adapter in
`Arduino_Core_STM32/libraries/AsyncFatFSSDIO/tools/prepare_asyncfatfs.py`
injects a payload allocation path before the normal cache allocator. Its
address-order and full-sector modulo placement accepted any acknowledged,
unlocked, unretained page. Consequently it could replace a clean exFAT bitmap
even with seven released dirty payload pages present. This explains the
`unexpected_preference_bypass` snapshot; changing only the upstream allocator
cannot fix that early return.

The adapter now recognizes the bitmap's first/current cursor clusters from
mounted volume state, independently of tracing. Both placement paths preserve
its clean page when another reusable page exists or released dirty/in-flight
payload can become reusable on ACK. With bitmap residency, address-order
placement replaces the full-cache modulo requirement. Locked/retained pages
remain owned; when no page can become reusable on ACK, fallback eviction still
permits progress. Other stale clean metadata can still be reused for gathering
DMA batches, rather than reserving the entire cache after mount.

The upstream preference independently had a DIRTY-to-WRITING gap: submitting
all released data removed the DIRTY candidates and allowed metadata eviction
before ACK. The upstream helper and observational classifier now include
WRITING and exclude retained pages that cannot become reusable on ACK. Neither
change adds runtime fields, buffers, blocking waits or on-disk layout changes.

## Verification

- `tests/run_find_free_diagnostic.ps1`: classifier purity, bitmap scan budget,
  and new cache preference regression passed with journal off/on. The new
  regression fails against the original allocator during the in-flight phase.
- External SDIO cache regression reproduces the seven-dirty-pages/one-bitmap
  snapshot and fails with the original adapter. It covers in-flight pages,
  ACK reuse, fragmented bitmap cursor storage and retained-page fallback.
- Identical simulated exFAT benchmark, 10 MB and 256 sectors/cluster: original
  adapter evicted the bitmap 77 times per pass; corrected adapter evicted it
  once per pass, without `unexpected_preference_bypass`. Repeated benchmark,
  byte verification, partial read/modify/write, ownership and durable shutdown
  passed. Multiblock DMA remains active, but smaller/split batches increase
  transfer counts; this is not a demonstrated throughput or worst-latency gain
  on physical hardware.
- External integration also passed exFAT with journal, release exFAT without
  tracing, and release FAT32. Backend contract tests cover direct buffer
  addresses, segment splitting, reset/reentry, failure and timeout.
- Explicit upstream profiles `fat_only`, `fat_lfn`, `exfat_only`,
  `exfat_freefile`, `lfn_exfat`, plus the journal/no-journal benchmark passed.
- The default first case of `run_exfat_tests.ps1` fails at `test_exfat.c:2877`
  with the current default configuration, identically with original and
  corrected source. Explicit external configurations pass. The existing local
  `AFATFS_DEBUG` configuration edit was preserved.

Hardware follow-up: rebuild through the SDIO adapter and compare bitmap
evictions, DMA batch distribution, throughput and actual maximum request
latency on the same card. The original fixed 3 MiB diagnostic does not identify
the cause of the 10–20 ms maximum elsewhere in the pass.
