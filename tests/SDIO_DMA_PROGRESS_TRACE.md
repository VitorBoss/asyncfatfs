# DCOUNT, DMA and completion-IRQ correlation

## DAT0 physical-level sampling

The same native snapshot now includes `dat0Valid` / `dat0High`, rendered as
`dat0_valid=1, dat0=0|1` or `dat0_valid=0, dat0=unavailable` on each retained
poll/IRQ sample. The configured `pin_d0` maps to its existing GPIO port; its
IDR is read directly without pin reconfiguration, clock enable, pull changes
or writes to output registers. Invalid/unconfigured pins stay unavailable.

The flags fit existing snapshot bit-field storage; no sample-buffer capacity
or DMA/cache ownership changes. All collection and reporting remains under
`AFATFS_DEBUG`, with no new live output. Any live diagnostics require both
debug flags. DAT0 is a raw signal: payload bits can also be low, so only a
persistent low level correlated with stalled counters supports card busy.
Foreground samples cannot replace exact DAT0/CLK edge capture.

Tests exercise low during a stalled transfer, high at completion IRQs,
unknown pin availability, retained sample copies, small/zero capacities,
and post-pass formatting of available/unavailable states.

Validation passed for host debug, small/zero trace capacities and release with
VERBOSE alone, plus F103/F745 SD/MMC compilation and PlatformIO F446 debug/release.
Release ELF auditing confirms DAT0 text and hardware trace symbols are absent.
F446 RAM remains 33,368 bytes with debug and 18,244 bytes without debug; release
flash remains 69,668 bytes. Physical busy timing still requires a board run.

The SDIO integration now retains a hardware timeline for the slowest whole-pass
session and the slowest session involved in the maximum write request. Session
ordinals match the preceding peak-latency report.

## PFCTRL counter correction

Raw NDTR/CNDTR values are now explicitly labeled `dma_rx_counter_raw` and
`dma_tx_counter_raw`. Snapshots record the live PFCTRL bit separately for each
stream. For the active direction and actual segment size:

- Peripheral flow: transferred bytes = `(65535 - raw) * 4`.
- DMA flow: remaining bytes = `raw * 4`.
- The other byte count is derived from the segment's total bytes.

For seven sectors, raw PFCTRL values 65535, 65375 and 64639 mean respectively
0/3584, 640/2944 and 3584/0 transferred/remaining bytes. These are DMA-side
bytes; DCOUNT describes the SDIO data path and may lag because of FIFO data.
The normalized values are printed with `dma_flow` and `dma_progress_valid`.
IDMA, unavailable counters and samples outside the current batch's range are
explicitly invalid/unavailable. They are never clamped to false completion.

`dma_payload_complete_observed` and `dma_payload_complete_us` replace the
incorrect raw-zero milestone. A nonzero PFCTRL NDTR can represent a complete
payload. Conversely, a TC/abort interrupt on a partial batch does not make it
complete. Every trace retains its own segment byte count for later rendering.

Tests exhaustively cover every word offset of a seven-sector batch in normal
and peripheral flow, both RX and TX; they reproduce the physical log values,
reject invalid/stale samples, preserve IDMA unavailability, and exercise partial
abort, nonzero-NDTR completion and completion during submission. The actual
filesystem mock now models PFCTRL too, preventing regression to zero-only tests.
PlatformIO `f446` and `f446_release` build successfully; release binaries are
audited for absence of normalized trace APIs/text, including VERBOSE-only host
configuration. F103/F745 SD/MMC compilation also covers channel/stream DMA.
The correction adds 16 bytes of debug timeline metadata. PlatformIO F446 release
remains at 18,244 bytes RAM / 69,668 bytes flash, unchanged from the preceding
build. No live printing was added; debug/verbose guards are preserved.

## Collection

- Poll samples contain `DCOUNT` bytes, raw RX/TX DMA counters,
  DMA state, HAL state, peripheral STA and pending DMA TC flags. External DMA
  is configured for 32-bit transfers: one count represents four bytes. Native
  HAL macros read NDTR on streams and CNDTR on channels.
- Existing DMA and SDIO/SDMMC IRQ handlers are observed before and after their
  original HAL call. The first DMA TC entry, DATAEND entry and exit with HAL
  ready remain available independently of detailed-buffer overflow.
- Foreground observations retain the first zero DCOUNT and normalized full DMA payload transfer.
  These are sampling bounds, not hardware edge timestamps; compare pending
  flags with IRQ entry timestamps before attributing delay to interrupt service.
- IDMA explicitly reports external counters unavailable. No zero count or
  external DMA completion interrupt is fabricated for that hardware.
- Collection is armed before submission, covering a transfer that completes
  before the submission API returns. Foreign-controller events are ignored;
  completed traces remain immutable. IRQ writers publish bounded immutable
  records under a short interrupt mask, preserving the incoming mask state.
- No callback registration/replacement, payload copies, card commands, polling
  or UART output occurs in the IRQ observer. DMA and filesystem ownership rules
  remain unchanged.

All types, hooks, storage and reports require `AFATFS_DEBUG`. No new live output
was added. Existing live failure diagnostics still require both debug flags.
The supplied build scripts propagate the selected AsyncFatFS configuration to
native SDIO translation units. Manual builds must enable the same flag across
both libraries; native SDIO remains independent of AsyncFatFS source headers.

## Reading the next board log

Look for `SDIO hardware timeline: scope=peak` and matching `SDIO progress` rows.
`*_observed` distinguishes an absent event from a valid event at time zero.

| Evidence | Interpretation |
| --- | --- |
| Nonzero counters persist with TX FIFO full | Output/card-side progress paused while data was available. |
| Normalized full DMA payload and TC flag pending before DMA IRQ entry | DMA interrupt delivery/service lag. |
| DCOUNT zero and DATAEND pending before SD IRQ entry | SDIO completion pending before service; correlate DMA IRQ too. |
| Long IRQ entry-to-exit or late HAL-ready exit | HAL handler/callback/preemption delay. |
| Early HAL-ready exit, late foreground ready observation | Polling/scheduling recognition delay. |

The evidence separates controller progress from software completion delay; it
does not by itself identify internal flash operations or an electrical fault.

Default detail storage is 16 progress samples and 8 IRQ events per retained
timeline. Progress storage preserves the initial and most recent samples when
capacity is at least two. Omitted counts make truncation explicit. Capacities
can be zero while completion milestones remain enabled. Poll storage interval
defaults to 1000 us; zero counters are also retained as milestones.

## Validation

- Deterministic tests distinguish a 10 ms nonzero-counter stall from counters
  zero at 200 us with completion handlers delayed until 11 ms. They cover clock
  wrap, FIFO/IRQ record overflow, foreign-controller rejection, immutable
  completed traces, immediate IRQ during submission and IDMA unavailability.
- Real-filesystem 10 MB exFAT with injected late stalls, journal with small
  trace capacities, zero detail capacities, and release with VERBOSE alone
  pass. Reports are checked for correlated hardware timelines and IRQ milestones.
  Data verification, partial updates, multiblock DMA and durable remounts pass.
- F446RE/F745ZG SD/MMC firmware links in debug/release; release ELF checks reject
  new APIs, trace storage and report strings. F103ZE/F207ZG and H562RI SD/MMC
  benchmark sources compile, covering CNDTR, stream NDTR and IDMA configurations.
- Cortex-M4 backend BSS grows from 6922 to 11278 bytes in debug (+4356 bytes).
  Release remains 106 bytes BSS / 1706 bytes text. No native `sd_t` fields or
  payload buffers were added. No board was flashed.

The driver tests expose `--progress-capacity` and `--irq-capacity` to exercise
bounded/zero storage. Rebuild the normal benchmark with `AFATFS_DEBUG` for the
next physical-card run; no verbose output is needed for post-pass timelines.
