# Actual write-peak tracing

The SDIO integration now retains filesystem and transport evidence for the
actual maximum measured write request, rather than only the request at 3 MiB
and the first 64 transport sessions. The fixed diagnostic remains available.

All added instrumentation, types, storage and report code is gated by
`AFATFS_DEBUG`. No live output was added. Any live tracing must also require
`AFATFS_DEBUG_VERBOSE`; defining VERBOSE alone cannot enable tracing.
Three legacy live `fprintf` guards in AsyncFatFS were tightened to require
both flags; the verbose-only release regression checks their text is absent.
Immediate detailed SDIO failure snapshots/history also require both flags;
the normal fatal-error message remains available without diagnostics.

## Evidence retained

- Matching request index, file offset and duration in `Max write latency`,
  `Peak write diagnostic` and `SDIO peak request`.
- Sampled filesystem phase histogram for the maximum, longest fwrite and
  benchmark poll/yield, and number of calls.
- Per-request transport deltas for submission, DMA wait, card wait and polling;
  bounded retention of the slowest completed sessions in that request, including
  sessions started earlier and an unfinished session at acceptance.
- Independent slowest whole-pass session, first observed HAL/DMA-ready time,
  maximum gap between polls, longest backend poll and slow-state register sample
  (`HAL State`, `STA`, `DCOUNT`). Final fsync is measured separately.

These are foreground observations. DMA wait can include interrupt/scheduling
delay. A whole session can extend before the request; its duration must not be
added to the request counter deltas. Filesystem phases overlap transport timing.

## Validation

- Deterministic backend test injects a 12 ms session after initial records fill,
  separates 10 ms DMA wait and 2 ms programming wait, checks register snapshot,
  retained late session, clock wrap, observation purity and peak preservation.
- Real-filesystem benchmark with delayed DMA injects late stalls away from the
  3 MiB diagnostic and asserts matching maximum request/phase/transport indexes.
  Covered 10 MB exFAT with 128 KiB clusters, empty record capacities, and small
  capacities with the journal. Byte checks, partial writes and durable remount
  continue passing.
- Release exFAT runs pass, including `AFATFS_DEBUG_VERBOSE` defined without
  `AFATFS_DEBUG`.
- STM32F446RE and STM32F745ZG SD/MMC firmware compiles and links in debug and
  release. Release checks inspect defined symbols and ELF diagnostic strings,
  rejecting request trace APIs, trace storage and new report text. No board was
  flashed.
- Cortex-M4 backend object: debug BSS 3002 -> 6922 bytes (+3920). Release remains
  106 bytes BSS and 1706 bytes text, identical to the preceding backend build.
  Additional phase snapshots use debug-only benchmark stack storage.

Reproduce from Arduino_Core_STM32:

```text
python libraries/AsyncFatFSSDIO/tests/run.py --exfat --cluster-sectors 256 --file-size-mb 10 --inject-latency
python libraries/AsyncFatFSSDIO/tests/run.py --exfat --cluster-sectors 256 --trace-capacity 0 --peak-capacity 0 --inject-latency
python libraries/AsyncFatFSSDIO/tests/run.py --exfat --cluster-sectors 256 --trace-capacity 2 --peak-capacity 2 --inject-latency --journal
python libraries/AsyncFatFSSDIO/tests/run.py --exfat --cluster-sectors 256 --no-debug --debug-verbose
```

On hardware, enable `AFATFS_DEBUG`, rebuild and collect the post-pass report.
The test-only `--inject-latency` option is not used by the firmware build.
