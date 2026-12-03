#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "asyncfatfs_config.h"
#include "sdcard_write_trace.h"
#include "sdcard_read_trace.h"
#include "sdcard_spi_port.h"

// Board integration supplied by benchmark_card.c and the C SD-card driver.
// Starts initialization; true means accepted, not yet ready. Advance with
// sdcard_poll() until benchmarkCardReady() or benchmarkBackendFailed().
#ifdef __cplusplus
extern "C" {
#endif
bool sdcard_poll(void);
bool benchmarkBeginCard(void);
bool benchmarkCardReady(void);
void benchmarkEndCard(void);
bool benchmarkBackendFailed(void);
#ifdef AFATFS_DEBUG
bool benchmarkWaitingForCard(void);
void benchmarkWriteTraceBegin(void);
void benchmarkWriteTraceEnd(void);
const sdcardWriteTrace_t *benchmarkWriteTraceGet(void);
void benchmarkReadTraceBegin(void);
void benchmarkReadTraceEnd(void);
const sdcardReadTrace_t *benchmarkReadTraceGet(void);
#endif
uint32_t benchmarkSectorCount(void);
uint32_t benchmarkReadSectors(void);
uint32_t benchmarkWrittenSectors(void);
#ifdef __cplusplus
}
#endif

void benchmarkSetup();
void benchmarkLoop();
