// Benchmark-facing names stay separate from the reusable C SD-card driver.
#include "sdcard_impl.h"
#include "benchmark_port.h"

bool benchmarkBeginCard(void)
{
    return sdcardSpi_init();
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
