#pragma once
#include "../../examples/SPI/sdcard_spi_port.h"
#include "../../examples/SPI/benchmark_port.h"

#include "sdcard_async_port.inc"

// Host implementation of the C port contract; only the simulator uses C++.
static bool mockSpiBusy;
static unsigned mockSpiBusyQueries;
static unsigned mockSpiAcquisitions;

bool spiIsBusy(void)
{
    mockSpiBusyQueries++;
    return mockSpiBusy;
}

static bool mockDmaEnabled;
bool sdcardSpi_configureDma(bool enabled)
{
    mockDmaEnabled = enabled;
    return true;
}

void sdcardSpi_portInit(void)
{
    sdcardSpi_abortTransfer();
    memset(sdcardSpi_workspace(), 0, sizeof(sdcardSpiWorkspace_t));
    mockCard.mosi = PB15;
    mockCard.miso = PB14;
    mockCard.sck = PC7;
    pinMode(PC6, OUTPUT);
    digitalWrite(PC6, HIGH);
}

void sdcardSpi_portEnd(void)
{
    sdcardSpi_abortTransfer();
}

void sdcardSpi_setClock(uint32_t frequency)
{
    (void)frequency;
    assert(!asyncCount);
    memset(&asyncWorkspace, 0, sizeof(asyncWorkspace));
}

bool sdcardSpi_acquire(uint32_t frequency)
{
    assert(!mockSpiBusy && !mockCard.selected);
    mockSpiAcquisitions++;
    mockCard.clock = frequency;
    return true;
}

void sdcardSpi_chipSelect(bool selected)
{
    digitalWrite(PC6, selected ? LOW : HIGH);
}

uint32_t sdcardSpi_millis(void)
{
    return millis();
}

#ifdef AFATFS_DEBUG
static uint32_t benchmarkTimestampStep;

uint32_t sdcardSpi_micros(void)
{
    benchmarkClock += benchmarkTimestampStep;
    return static_cast<uint32_t>(benchmarkClock);
}
#endif

uint8_t xchg_spi(uint8_t value)
{
    assert(!asyncCount);
#ifdef AFATFS_DEBUG
    benchmarkClock++;
#endif
    return mockCard.transfer(value);
}

void xmit_spi_multi(const uint8_t *buffer, uint16_t count)
{
    (void)sdcardSpi_startTransfer(buffer, NULL, count);
}

void rcvr_spi_multi(uint8_t *buffer, uint16_t count)
{
    (void)sdcardSpi_startTransfer(NULL, buffer, count);
}

extern "C" uint16_t benchmarkDriverCrc16(uint16_t checksum, uint8_t value);
