# exFAT: known allocation tail

This records the initial cursor-only optimization. The subsequent allocation
cache policy and measured reduction of total waits are documented in
[EXFAT_ALLOCATION_LATENCY.md](EXFAT_ALLOCATION_LATENCY.md).

The 3-MiB `file.fat_cursor` interval includes asynchronous cache pressure and
backend progress; it is not exclusive CPU time spent walking the FAT.

For an allocation created and extended by the current handle, the final cluster
already has a known EOC. `exfatAllocationExact` records this proof in an unused
bit of the existing runtime flags. Seeking across that final cluster no longer
needs a FAT read. Existing nonempty FAT-linked streams remain conservative:
their rounded DataLength can underestimate allocation, so they still traverse
the FAT, including any allocated tail. Partial truncation invalidates the proof;
an empty truncate establishes it again. No disk layout, CRC, cache size or
durability barrier changes.

## Before/after experiment

`run_exfat_cursor.ps1` compares isolated library snapshots, using eight cache
sectors, 4-KiB clusters, 2048-byte requests and a 4-MiB file. It verifies the
entire payload after close, clean unmount and remount. Counts include metadata.

| Journal | Reads before/after | Writes before/after | 3-MiB polls before/after | FAT-cursor polls before/after |
| --- | --- | --- | --- | --- |
| Off | 3126 / 3125 | 11276 / 11276 | 26 / 26 | 18 / 0 |
| On | 14177 / 14176 | 11597 / 11597 | 68 / 68 | 18 / 0 |

This removes a redundant lookup, but does **not** demonstrate a shorter overall
3-MiB request: cache pressure is subsequently observed during allocation.
Hardware timing is required before claiming a reduction of the reported 7.7 ms.
The focused test also verifies that reopening a FAT-linked stream with a hidden
allocated tail follows that tail instead of falsely treating it as EOF.

## Validation and limits

- exfat_only, exfat_freefile and lfn_exfat regression profiles passed, including
  recovery, backend failures, extended API and clean shutdown tests.
- Direct STM32 ARM compilation passed. Writable library storage is unchanged:
  9648 bytes, including the 4096-byte, eight-sector cache.
- XC16 normal and short enums preserve static storage exactly against the
  pre-change snapshot. With default journal-off configuration and diagnostics,
  internal library plus C driver stack bounds are 356 and 360 bytes respectively.
  These bounds exclude application callbacks, compiler/libc routines, hardware
  port hooks and interrupts; they do not certify whole-firmware peak stack.
- Optional journal-on combined stack already exceeded 400 before this change
  (434 bytes with normal enums); this change does not establish a sub-400 bound
  for that configuration.
- The SPI regression stopped at the reset/cancellation assertion in
  `arduino_benchmark_backend.cpp:148`. That executable links the driver and
  bridge, not asyncfatfs.c, so this is independent of the cursor modification.
  Its exhaustive CRC7 (32768 combinations) and CRC16 (16777216 combinations)
  checks run before that assertion and passed. Do not interpret this run as a
  complete protocol regression pass.

Generated measurements are under `tests/build/exfat-cursor/`. The driver, CRC
implementation and SPI protocol were not modified by this optimization.
