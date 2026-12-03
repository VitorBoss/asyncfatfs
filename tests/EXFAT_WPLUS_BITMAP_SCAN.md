# exFAT w+ cache preference and page-local bitmap scan

The device trace showed that the bitmap was the only clean replacement among
seven dirty pages, all with discardable=0. The benchmark uses w+; the earlier
write-only hint excluded that mode. At 3 MiB the search then examined occupied
clusters 40..1088 before finding free cluster 1089.

## Production changes

Released payload sectors of normal exFAT files now receive the discardable hint
for w+, r+ and other writable modes as well. This affects replacement preference,
not ownership: dirty/in-flight pages cannot be evicted, successful ACK is still
required before reuse, and acquiring read retention clears the hint. Active
reads, locks and retain counts keep their original protection. Allocation and
publication barriers, CRC and the SPI driver are unchanged.

The allocation search now acquires the current bitmap page once and examines
its bits directly until the page boundary, search limit or existing 256-candidate
poll budget. It never saves the borrowed pointer across returns, runs cache/I/O
operations while examining that page, modifies bitmap data, or pins another
cache entry. A page boundary follows the existing bitmap-stream FAT traversal,
including fragmented bitmap files. Geometry and bitmap-length checks remain.

For 1049 occupied candidates followed by one free candidate within a bitmap
page, five polling calls now make five page acquisitions instead of 1050.
The logical 1050 checks and four budget yields remain. Debug bitmap-hit counts
therefore no longer equal bit-check counts; `searchChecks` and range totals
continue to describe candidates actually examined.

## Before/after checks

The isolated baseline is `tests/build/exfat-update-scan/before/lib`.
`run_exfat_cursor.ps1 -UpdateHandle -RequireAllocationImprovement` exercises w+,
eight cache sectors, 4-KiB clusters, 2048-byte requests and a 4-MiB file with
fsync, close, unmount, remount and full payload verification.

| Journal off, simulated polls/sector I/O | Before | After |
| --- | ---: | ---: |
| Request at 3 MiB | 26 | 14 |
| Five-request window centered at 3 MiB | 82 | 58 |
| Worst request | 30 | 18 |
| Write requests plus fsync | 28706 | 22566 |
| Read sectors, including metadata | 3125 | 55 |
| Written sectors, including metadata | 11276 | 11276 |

With journal on, the target falls from 68 to 14, reads from 14176 to 131 and
writes remain 11597. A slower backend (delay 17) also passes strict target,
window, worst-request, whole-write+fsync and read-count improvement checks, with
equal writes. These are synthetic poll counts, not measured STM32 microseconds.
The device's 128-KiB clusters differ from this 4-KiB fixture; on-device latency
and throughput still require another run. Physical CMD25 session counts and
wire time are not modeled by this fixture.

`exfat_bitmap_scan.c` checks both search conditions against a scalar bitmap
oracle, unaligned starts, end-of-byte/page/volume limits, fragmented bitmap
traversal, malformed lengths and the unchanged 256-candidate bound. Its warm
1050-check test verifies five acquisitions and no backend reads or writes.
The w+/trace tests verify reads before fsync, a 17-byte partial-sector update,
preservation of surrounding bytes, and equal I/O with tracing enabled/disabled.

exfat_only, exfat_freefile, lfn_exfat, FAT legacy/only/LFN, focused multiread,
backend, integration and deferred-directory regressions passed. Exhaustive
CRC7/CRC16 checks passed against the unchanged C driver.

## Production resources

No new runtime structures, static buffers or stored scan pointers were added.
Cache capacity stays at eight 512-byte sectors.

| ABI/configuration | Static RAM before/after | Internal stack before/after |
| --- | --- | --- |
| ARM library | 9648 / 9648 | Existing function frames unchanged |
| XC16 normal enums, journal off | 9414 / 9414 | Library 298 / 284; with C driver 356 / 342 |
| XC16 short enums, journal off | 9394 / 9394 | Library 302 / 280; with C driver 360 / 338 |
| XC16 normal enums, journal on | 9414 / 9414 | Library 376 / 376 |
| XC16 short enums, journal on | 9394 / 9394 | Library 378 / 376 |

ARM objects were compared using the isolated baseline with identical feature
flags and AFATFS_DEBUG explicitly undefined. The conservative direct-call bound
including the compiled C driver/port remains 552 / 552; this combines some
mutually exclusive state paths. These internal bounds exclude callbacks,
interrupts and external leaves and are not whole-firmware high-water readings.
The requirement checked here is no increase, not a new sub-400 ARM guarantee.
Debug tracing retains its separately authorized extra storage and is absent
from production symbols/strings; the release storage audit passed.

Generated evidence is under `tests/build/exfat-update-scan/`.
