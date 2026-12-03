# exFAT allocation latency: preserve reusable metadata

This records the initial write-only policy. The subsequent
[w+ and bitmap-scan change](EXFAT_WPLUS_BITMAP_SCAN.md) extends it to update
handles and removes per-candidate cache lookup overhead.

The baseline for this experiment already includes the known-tail cursor
optimization in `EXFAT_CURSOR_OPTIMIZATION.md`. At 3 MiB, its remaining allocation
search waited for eight payload writes and a bitmap read. The metadata was being
evicted while released payload remained dirty, then reread at the next cluster.

## Change

Released sectors of normal exFAT **write-only** handles become discardable cache
entries. Dirty and in-flight entries remain ineligible for replacement; reuse
still requires their successful backend ACK. Read/write handles retain their
previous read-locality policy.

When the cache is full and its replacement candidate is a clean, nondiscardable
page, exFAT first makes unlocked, discardable writer data reusable through the
existing asynchronous flush path. It then replaces the acknowledged payload
instead of the metadata. This is a soft preference, not a pin: without eligible
dirty payload, the original replacement remains available. Existing lock and
retain ownership, write ordering, journal capture and durability barriers remain
in effect. No new runtime fields, buffers, recursion or blocking loops were added.

## Reproducible before/after results

`run_exfat_cursor.ps1 -OutputDirectory tests/build/exfat-allocation
-Baseline tests/build/exfat-allocation/before/lib -RequireAllocationImprovement`
compares an isolated pre-change library snapshot against the working library.
The workload uses eight cache sectors, 4-KiB clusters, 2048-byte requests and a
4-MiB file, followed by fsync, close, clean unmount, remount and full readback.
The complete pass includes metadata sector I/O. An additional run uses
`-IoDelay 17` and a separate output directory.

The figures below count simulated asynchronous polls, **not STM32 microseconds**.

| Metric, journal off | Before | After |
| --- | ---: | ---: |
| Request starting at 3 MiB | 26 | 14 |
| Five-request window centered at 3 MiB | 82 | 58 |
| Worst request in the entire file | 30 | 18 |
| Write requests plus final fsync | 28706 | 22566 |
| Read sectors, including metadata | 3125 | 55 |
| Written sectors, including metadata | 11276 | 11276 |

At delay 17, the target falls from 221 to 119 polls, the window from 697 to 493,
the worst request from 255 to 153, and write+fsync from 244001 to 191811.
The improvements therefore do not merely move the wait to an adjacent request
or final fsync. With the optional journal enabled, the delay-2 target falls from
68 to 14, reads from 14176 to 131, and writes stay at 11597. Both journal settings
pass the script's strict reduction checks for target, window, worst request,
complete write+fsync and reads, with exactly equal write counts.

Actual milliseconds and throughput must be measured again on the STM32/card.
Subsequent inspection found that the hardware benchmark opens with `w+`, while
this synthetic workload opens with `w`. The write-only discard hint does not
cover `w+`; these figures therefore do not establish equal cache behavior for
the hardware workload. The later FIND_FREE_TRACE.md study records access modes
and eviction-time state explicitly.
The fixture counts sector I/O; it does not model SPI wire time or count physical
CMD25 sessions. No driver, CRC or multiblock protocol code changed.

## Validation

- exfat_only, exfat_freefile and lfn_exfat regression profiles passed. They use
  four cache sectors and exercise interrupted operations, backend failures,
  recovery, extended APIs, data verification and shutdown.
- FAT legacy/only/LFN, focused multiread, backend, integration and deferred
  directory profiles passed. Journal-on/off A/B checks passed, including dirty
  read-only mounts with zero writes when journal recovery is disabled.
- Both performance delays and journal settings pass full payload readback after
  clean remount. The focused cursor test still follows a reopened hidden tail.
- Exhaustive CRC7 (32768 combinations) and CRC16 (16777216 combinations) checks
  passed against the unchanged actual C SPI driver.
- STM32 ARM objects compiled. Library writable storage remains 9648 bytes,
  including the 4096-byte, eight-sector cache. No runtime layouts changed.
  Existing compiler-reported function frames remain unchanged; the new bounded
  scan is kept out of the inlined allocator's frame with `noinline`.
- XC16 static sections exactly match the pre-change snapshot: 9414 bytes with
  normal enums and 9394 with short enums. Default journal-off internal stack
  bounds remain 298/302 bytes for the library, 356/360 including the C driver.
  Bounds exclude application callbacks, external compiler/libc functions,
  hardware hooks and interrupts; these are not whole-firmware stack guarantees.

## Pre-existing limitations

The general `default` regression fails its GPT-rejection assertion at
`test_exfat.c:2877`. The identical assertion fails with the isolated pre-change
library. The independent SPI reset/cancellation failure documented in the cursor
report was not changed or counted as a pass. Journal-on combined XC16 stack was
already above 400 bytes and remains outside the sub-400 default configuration
claim. Do not interpret these results as a completely passing global suite.

The ARM conservative direct-call bound also does not establish a sub-400 stack:
the library+driver graph was already 512 bytes in the preceding cursor build.
The initial inline cache scan added eight bytes; extracting the bounded scan
restored every existing ARM function frame to its prior size. These graph bounds
combine some paths from mutually exclusive state-machine states and are not
measurements of actual stack high-water marks. Nevertheless, a sub-400 STM32
claim requires additional analysis or stack work; the XC16 result alone does
not prove it.

Generated build logs and measurements are under `tests/build/exfat-allocation/`.
