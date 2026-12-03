#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dspic_spi_board_model.h"
#define SDCARD_DSPIC_BOARD_HEADER "../../tests/dspic_spi_board_model.h"
#include "../ports/dspic33e/sdcard_spi_port.c"

modelSpiStatus_t modelStatus;
uint16_t SPI3CON1;
uint16_t SPI3_flags;
uint16_t SPI3_data_size;
uint8_t *volatile SPI3_rx_ptr;
uint16_t modelInterruptEnabled;
uint16_t modelInterruptFlag;
bool modelSelected;
bool modelOtherBusy;
uint32_t modelTime;
static uint8_t *engineTransmit;
static uint8_t wireTransmit[512];
static uint16_t engineIndex;
static unsigned settingsCalls;
static unsigned settingsChanges;
static unsigned engineStarts;
static unsigned engineReads;
static bool stalledControl;

uint16_t modelRead(void)
{
    modelStatus.bits.SPIRBF = false;
    return 0x5A;
}

void modelWrite(uint16_t value)
{
    assert(value == 0xA5 && !modelInterruptEnabled);
    modelStatus.bits.SPIRBF = !stalledControl;
}

void SPI3_set(uint16_t settings)
{
    assert(!(SPI3_flags & 1));
    settingsCalls++;
    if (settings != SPI3CON1) {
        settingsChanges++;
        SPI3CON1 = settings;
    }
}

void SPI3_write(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored)
{
    assert(transmit && count && count <= 512 && !ignored && !(SPI3_flags & 1));
    assert(!(SPI3_flags & 0x600)); // No legacy token-wait mode.
    engineTransmit = transmit;
    SPI3_rx_ptr = receive;
    SPI3_data_size = count;
    SPI3_flags |= 1;
    engineIndex = 0;
    engineStarts++;
}

void SPI3_read(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored)
{
    assert(transmit && receive); // Never overflow the original 64-byte fallback.
    engineReads++;
    SPI3_write(transmit, count, receive, ignored);
}

static uint8_t wireByte(uint16_t index)
{
    return (uint8_t)(index * 13 + 7);
}

static void engineInterrupt(void)
{
    assert(modelInterruptEnabled && (SPI3_flags & 1) && SPI3_data_size);
    uint16_t width = (SPI3CON1 & 0x400) ? 2 : 1;
    for (uint16_t index = 0; index < width; index++) {
        wireTransmit[engineIndex + index] = engineTransmit[width == 2 ? 1 - index : index];
    }
    if (SPI3_rx_ptr) {
        if (width == 2) {
            SPI3_rx_ptr[0] = wireByte(engineIndex + 1);
            SPI3_rx_ptr[1] = wireByte(engineIndex);
        } else {
            SPI3_rx_ptr[0] = wireByte(engineIndex);
        }
        SPI3_rx_ptr += width;
    }
    engineTransmit += width;
    engineIndex += width;
    SPI3_data_size -= width;
    if (!SPI3_data_size) {
        SPI3_flags &= ~1U;
    }
    modelTime += width;
}

static void finish(void)
{
    while (SPI3_flags & 1) {
        assert(spiIsBusy() && sdcardSpi_transferStatus() == 0);
        engineInterrupt();
    }
    assert(sdcardSpi_transferStatus() == 1);
    assert(!(SPI3CON1 & 0x400));
}

int main(void)
{
    uint8_t storage[516];
    uint8_t outgoing[512];
    uint8_t *buffer = storage;
    sdcardSpi_portInit();
    modelInterruptEnabled = 1;
    assert(!spiIsBusy() && !modelSelected);
    assert(sdcardSpi_acquire(400000) && SPI3CON1 == 0x134); // 312.5 kHz.
    unsigned changed = settingsChanges;
    assert(sdcardSpi_acquire(400000) && settingsChanges == changed);
    assert(sdcardSpi_acquire(20000000) && SPI3CON1 == 0x137); // 20 MHz.
    modelOtherBusy = true;
    assert(spiIsBusy() && !sdcardSpi_acquire(400000));
    modelOtherBusy = false;
    spiWorkspace.busAcquired = true;
    assert(spiIsBusy());
    spiWorkspace.busAcquired = false;
    SPI3_flags = 1;
    assert(spiIsBusy());
    sdcardSpi_abortTransfer();
    assert(SPI3_flags == 1); // An idle port must not abort another owner.
    SPI3_flags = 0;
    assert(xchg_spi(0xA5) == 0x5A && modelInterruptEnabled && !spiIsBusy());
    sdcardSpi_chipSelect(true);
    for (unsigned alignment = 0; alignment < 4; alignment++) {
        buffer = storage + alignment;
        for (uint16_t count = 1; count <= 18; count++) {
            spiWorkspace.normalizeWithCrc = true;
            assert(sdcardSpi_startTransfer(NULL, buffer, count));
            bool words = !(count % 2) && !((uintptr_t)buffer % 2);
            assert(spiWorkspace.normalizeWithCrc == words);
            assert(!sdcardSpi_startTransfer(NULL, buffer, count));
            finish();
            for (uint16_t index = 0; index < count; index++) {
                uint16_t original = words ? index ^ 1U : index;
                assert(buffer[index] == wireByte(original));
                assert(wireTransmit[index] == 0xFF);
            }
        }
    }
    spiWorkspace.normalizeWithCrc = false;
    unsigned starts = engineStarts;
    assert(sdcardSpi_startTransfer(NULL, storage, 512));
    assert(engineStarts == starts + 1 && SPI3_data_size == 512 && modelSelected);
    assert(!sdcardSpi_acquire(400000));
    finish();
    for (uint16_t index = 0; index < 512; index++) {
        assert(storage[index] == wireByte(index) && wireTransmit[index] == 0xFF);
        outgoing[index] = wireByte(index);
    }
    assert(sdcardSpi_startTransfer(outgoing, NULL, 512));
    assert(!(SPI3CON1 & 0x400));
    finish();
    for (uint16_t index = 0; index < 512; index++) {
        assert(outgoing[index] == wireByte(index) && wireTransmit[index] == outgoing[index]);
    }
    assert(sdcardSpi_startTransfer(NULL, storage, 512));
    engineInterrupt();
    // The patched ISR latches SPIROV, stops launching and releases SPI_BSY.
    SPI3_flags = (SPI3_flags & ~1U) | 2;
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    assert(!SPI3_data_size && !spiIsBusy());
    assert(sdcardSpi_startTransfer(NULL, storage, 512));
    modelStatus.bits.SPIROV = true;
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    assert(!modelStatus.bits.SPIROV && !spiIsBusy());
    stalledControl = true;
    assert(xchg_spi(0xA5) == 0xFF && spiWorkspace.failed);
    stalledControl = false;
    sdcardSpi_portInit();
    assert(!sdcardSpi_startTransfer(NULL, storage, 0));
    assert(!sdcardSpi_startTransfer(NULL, storage, 513));
    assert(!sdcardSpi_startTransfer(NULL, NULL, 10));
    assert(engineReads && settingsCalls);
    puts("dsPIC SPI3 port: SPI3_set, asynchronous RX/TX, clock, word order, alignment, busy/ownership, error/abort and synchronous control passed.");
    return 0;
}
