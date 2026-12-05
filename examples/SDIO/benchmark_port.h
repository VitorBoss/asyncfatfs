#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "asyncfatfs_config.h"
#include "AsyncFatFSSDIOTrace.h"
#ifdef __cplusplus
extern "C" {
#endif
bool sdcard_poll(void);
bool benchmarkBeginCard(void);
bool benchmarkCardReady(void);
void benchmarkEndCard(void);
bool benchmarkBackendFailed(void);
void benchmarkPrintFailure(void);
uint32_t benchmarkSectorCount(void);
uint32_t benchmarkReadSectors(void);
uint32_t benchmarkWrittenSectors(void);
#ifdef AFATFS_DEBUG
bool benchmarkWaitingForCard(void);
void benchmarkWriteTraceBegin(void);
void benchmarkWriteTraceEnd(void);
void benchmarkReadTraceBegin(void);
void benchmarkReadTraceEnd(void);
#endif
#ifdef __cplusplus
}
void benchmarkSetup();
void benchmarkLoop();
#endif
