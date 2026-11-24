#pragma once
#include "../../examples/sd_benchmark/sdcard_spi_port.h"
#include "../../examples/sd_benchmark/benchmark_port.h"

// Host implementation of the C port contract; only the simulator uses C++.
void sdcardSpi_portInit(void)
{
    mockCard.mosi = PB15;
    mockCard.miso = PB14;
    mockCard.sck = PC7;
    pinMode(PC6, OUTPUT);
    digitalWrite(PC6, HIGH);
}

void sdcardSpi_portEnd(void)
{
}

void sdcardSpi_setClock(uint32_t frequency)
{
    mockCard.clock = frequency;
}

void sdcardSpi_chipSelect(bool selected)
{
    digitalWrite(PC6, selected ? LOW : HIGH);
}

uint32_t sdcardSpi_millis(void)
{
    return millis();
}

uint8_t xchg_spi(uint8_t value)
{
    return mockCard.transfer(value);
}

void xmit_spi_multi(const uint8_t *buffer, uint16_t count)
{
    for (uint16_t index = 0; index < count; index++) {
        mockCard.transfer(buffer[index]);
    }
}

void rcvr_spi_multi(uint8_t *buffer, uint16_t count)
{
    for (uint16_t index = 0; index < count; index++) {
        buffer[index] = mockCard.transfer(0xFF);
    }
}

extern "C" uint8_t benchmarkDriverCrc7(uint8_t checksum, uint8_t value);
extern "C" uint16_t benchmarkDriverCrc16(uint16_t checksum, uint8_t value);
