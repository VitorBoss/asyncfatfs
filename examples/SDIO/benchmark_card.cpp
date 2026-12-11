#include <AsyncFatFSSDIO.h>
#include <SDIOExampleClock.h>
#include "benchmark_port.h"

#ifndef BENCH_MMC
#define BENCH_MMC 0
#endif
#ifndef BENCH_BUS_WIDTH
#if BENCH_MMC
#define BENCH_BUS_WIDTH SDIO_MODE_8B
#else
#define BENCH_BUS_WIDTH SDIO_MODE_4B
#endif
#endif
#ifndef BENCH_SD_CLOCK
#define BENCH_SD_CLOCK 25000000U
#endif

extern "C" bool benchmarkBeginCard(void)
{
    if (!SDIOExampleConfigureClock()) {
        return false;
    }
    // With no explicit pins, SDIO selects compatible entries from PinMap_SD_*.
    // Customize here before begin(), for example:
    // SDCard.setD0(PC_8); SDCard.setCMD(PD_2); SDCard.setSCK(PC_12);
    // SDCard.setInstance(SDMMC1);
    SDCard.setDataMode(BENCH_BUS_WIDTH);
    SDCard.setLogging();
#if defined(STM32F446xx) || defined(STM32H562xx) || defined(STM32F407xx)
    SDCard.setD0(PC8);
    SDCard.setD1(PC9);
    SDCard.setD2(PC10);
    SDCard.setD3(PC11);
    SDCard.setSCK(PC12);
    SDCard.setCMD(PD2);
#endif
#if defined(STM32F446xx) || defined(STM32H562xx)
    // WeAct 64pin boards have a detection pin on PA8, card present is HIGH
    SDCard.setDetectionInput(PA8, HIGH);
#endif
    if (!SDCard.setClock(BENCH_SD_CLOCK) || !AsyncFatFSSDIO::begin(SDCard, BENCH_MMC != 0)) {
        return false;
    }
    Serial.print(F("SDIO/SDMMC DMA, actual clock Hz="));
    Serial.println(SDCard.getActualClock());
    return true;
}
extern "C" bool benchmarkCardReady(void) { return AsyncFatFSSDIO::ready(); }
extern "C" void benchmarkEndCard(void)
{
    Serial.print(F("Multi-block DMA transfers read/write: "));
    Serial.print(AsyncFatFSSDIO::multiReadCount());
    Serial.print('/');
    Serial.println(AsyncFatFSSDIO::multiWriteCount());
    Serial.print(F("CMD25 write streams opened: "));
    Serial.println(AsyncFatFSSDIO::writeStreamCount());
    AsyncFatFSSDIO::end();
}
extern "C" bool benchmarkBackendFailed(void) { return AsyncFatFSSDIO::failed(); }
extern "C" void benchmarkPrintFailure(void)
{
#if defined(AFATFS_DEBUG) && defined(AFATFS_DEBUG_VERBOSE)
    Serial.print(F("SDIO HAL error=0x"));
    Serial.println(SDCard.getError(), HEX);
    sd_log_entry_t entry;
    for (uint32_t index = 0; index < SDCard.getLogCount(); index++) {
        if (!SDCard.getLog(index, entry)) {
            break;
        }
        Serial.print(F("op="));
        Serial.print(static_cast<unsigned>(entry.operation));
        Serial.print(F(" phase="));
        Serial.print(static_cast<unsigned>(entry.phase));
        Serial.print(F(" sector="));
        Serial.print(entry.address);
        Serial.print(F(" error=0x"));
        Serial.println(entry.error, HEX);
    }
#endif
}
extern "C" uint32_t benchmarkSectorCount(void) { return AsyncFatFSSDIO::sectorCount(); }
extern "C" uint32_t benchmarkReadSectors(void) { return AsyncFatFSSDIO::readCount(); }
extern "C" uint32_t benchmarkWrittenSectors(void) { return AsyncFatFSSDIO::writeCount(); }
#ifdef AFATFS_DEBUG
extern "C" bool benchmarkWaitingForCard(void) { return sdcard_sdioIsWaitingForCard(); }
extern "C" void benchmarkWriteTraceBegin(void) { sdcard_sdioTraceBegin(true); }
extern "C" void benchmarkWriteTraceEnd(void) { sdcard_sdioTraceEnd(); }
extern "C" void benchmarkReadTraceBegin(void) { sdcard_sdioTraceBegin(false); }
extern "C" void benchmarkReadTraceEnd(void) { sdcard_sdioTraceEnd(); }
#endif
