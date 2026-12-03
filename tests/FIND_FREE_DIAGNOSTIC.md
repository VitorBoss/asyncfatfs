# Detailed exFAT allocation-search observations

The later [event trace](FIND_FREE_TRACE.md) adds optional study storage under
AFATFS_DEBUG, with the user's debug RAM/stack limits explicitly lifted. The
no-extra-storage measurements below describe the earlier sampled-phase version.

With `AFATFS_DEBUG`, the existing 3-MiB write diagnostic now subdivides
`allocation.find_free` using the current search cursor and cache ownership:

| Output suffix | Observed condition |
| --- | --- |
| `bitmap_scan` | The needed bitmap sector is already readable in cache. |
| `cache_pressure` | No replaceable cache page, or the metadata-retention preference requires writer data to be flushed first. |
| `cache_flush` | The bitmap is absent and a cache write is in progress, preventing its read submission. |
| `bitmap_read` | The bitmap sector is being read, or a replacement page is available and its read still needs submission. |
| `bitmap_chain` | The bitmap cursor must first walk the bitmap file's FAT chain. |

An allocation blocked by another owner or by journal allocation blocking retains
the generic `allocation.find_free` classification. Existing active journal
phases still take priority. A readable bitmap takes priority over a concurrent
flush because that flush does not prevent the scan. The extra `Find-free detail
total` line sums the five child counters without counting them twice in the
existing phase totals or dominant-phase calculation.

These are sampled state-occupancy times (`observed_us`), not exclusive CPU
measurements. A scan that finishes inside one call may not appear separately;
sub-call transitions cannot be timed by these before/after snapshots. Card-wait
time can overlap read/flush occupancy and must not be added to it. The diagnostic
itself has sampling overhead. It performs no clock reads, I/O, cache allocation,
LRU updates or state-machine progress inside the library query.

All printing remains in `printWritePhases`, after the write pass and its fsync.
No fields, static counters, buffers or writable global variables were added.
The five new counters extend only the benchmark's existing automatic diagnostic
array. All new API labels, classification code, counter storage and output are
behind `AFATFS_DEBUG`.

## Checks

- `run_find_free_diagnostic.ps1` checks scan/read/chain, full/locked cache,
  soft cache pressure, active flush, readable bitmap during a flush, journal
  blocking and allocation ownership, with journal on and off. Every query is
  checked against byte-for-byte snapshots of filesystem state and cache.
- Eight-sector, 4-MiB write/fsync/remount/readback comparisons preserve I/O and
  simulated waits: journal off 55 reads/11276 writes, journal on 131/11597,
  both before and after this instrumentation.
- exfat_only, exfat_freefile and lfn_exfat debug regressions passed.
- STM32 debug/release object audits retain writable storage: benchmark 2058,
  library 9648, driver 56, STM32 port 108, bridge 0 bytes. The production build
  explicitly undefines AFATFS_DEBUG after imported PlatformIO definitions;
  diagnostic symbols and strings are absent there.
- STM32 benchmarkLoop's own frame is 296 bytes. XC16 library internal bounds
  remain 298/302 bytes, 356/360 with the C driver, for normal/short enums in
  the default journal-off configuration. Static sections match the snapshot.

The existing **whole STM32 stack limit below 400 bytes remains unproven**.
The preceding allocation study already found an over-400 conservative graph;
the local benchmark frame and XC16 bounds must not be interpreted as a
whole-firmware stack guarantee. External functions, callbacks and interrupts
are outside those internal bounds. This diagnostic does not resolve that
pre-existing constraint or the optional journal-on combined-stack limitation.

Generated evidence is under `tests/build/find-free/`.
