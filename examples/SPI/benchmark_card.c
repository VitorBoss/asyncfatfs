// Benchmark-facing names stay separate from the reusable C SD-card driver.
#include "sdcard_impl.h"
#include "benchmark_port.h"

#ifndef BENCH_SPI_DMA
#define BENCH_SPI_DMA 0
#endif

bool benchmarkBeginCard(void)
{
    return sdcardSpi_initWithDma(BENCH_SPI_DMA != 0);
}

bool benchmarkCardReady(void)
{
    return sdcard_isInitialized();
}

void benchmarkEndCard(void)
{
    sdcardSpi_shutdown();
}

bool benchmarkBackendFailed(void)
{
    return !sdcard_isFunctional();
}

#ifdef AFATFS_DEBUG
bool benchmarkWaitingForCard(void)
{
    return sdcard_isWaitingForCard();
}

void benchmarkWriteTraceBegin(void)
{
    sdcard_writeTraceBegin();
}

void benchmarkWriteTraceEnd(void)
{
    sdcard_writeTraceEnd();
}

const sdcardWriteTrace_t *benchmarkWriteTraceGet(void)
{
    return sdcard_writeTraceGet();
}

void benchmarkReadTraceBegin(void)
{
    sdcard_readTraceBegin();
}

void benchmarkReadTraceEnd(void)
{
    sdcard_readTraceEnd();
}

const sdcardReadTrace_t *benchmarkReadTraceGet(void)
{
    return sdcard_readTraceGet();
}

#endif

uint32_t benchmarkSectorCount(void)
{
    return sdcard_getBlockCount();
}

uint32_t benchmarkReadSectors(void)
{
    return sdcard_getReadCount();
}

uint32_t benchmarkWrittenSectors(void)
{
    return sdcard_getWriteCount();
}
