/* dsPIC33E adapter for the supplied SPI3 assembly engine. GPL-3.0-or-later;
 * see examples/SPI/LICENSE.sdcard. Protocol states stay in diskio.c.
 */
#include <string.h>
#include "sdcard_spi_port.h"
#ifdef SDCARD_DSPIC_BOARD_HEADER
#include SDCARD_DSPIC_BOARD_HEADER
#else
#include "sdcard_dspic33e_board.h"
#endif

// Matches the original assembly: SPI_BSY=0, SDCARD_RW=9, SDCARD_IDLE=10.
// Bit 1 is reserved by spi3_overrun.patch for a latched peripheral error.
#define SDCARD_SPI_BUSY_MASK 0x0001U
#define SDCARD_SPI_ERROR_MASK 0x0002U
#define SDCARD_SPI_WAIT_MASK 0x0600U
#define SDCARD_SPI_MODE16_MASK 0x0400U
#define SDCARD_SPI_MODE0_MASTER 0x0120U
#define SDCARD_SPI_PRESCALER_MASK 0x001FU
#define SDCARD_SPI_CONTROL_LIMIT UINT16_MAX
#define SDCARD_SPI_FLAGS (*(volatile uint16_t *)&SPI3_flags)
#define SDCARD_SPI_REMAINING (*(volatile uint16_t *)&SPI3_data_size)

enum {
    SPI_TRANSFER_IDLE,
    SPI_TRANSFER_ACTIVE
};

static sdcardSpiWorkspace_t spiWorkspace;
#ifdef AFATFS_DEBUG
static uint32_t spiStarted;
static uint32_t spiElapsed;
static uint32_t spiInterrupts;
static uint16_t spiRemaining;
static sdcardSpiFinishTrace_t spiFinish;
static sdcardSpiFailure_t spiFailure;

static void sdcardSpi_traceProgress(void)
{
    uint16_t remaining = SDCARD_SPI_REMAINING;
    if (remaining <= spiRemaining) {
        uint16_t processed = spiRemaining - remaining;
        spiInterrupts += (SPI3CON1 & SDCARD_SPI_MODE16_MASK) ? processed / 2 : processed;
    }
    spiRemaining = remaining;
}
#endif

sdcardSpiWorkspace_t *sdcardSpi_workspace(void)
{
    return &spiWorkspace;
}

bool spiIsBusy(void)
{
    return spiWorkspace.busAcquired || spiWorkspace.transferState == SPI_TRANSFER_ACTIVE ||
        (SDCARD_SPI_FLAGS & SDCARD_SPI_BUSY_MASK) || SPI3STATbits.SPITBF ||
        SPI3STATbits.SPIRBF || SDCARD_DSPIC_OTHER_BUSY();
}

bool sdcardSpi_configureDma(bool enabled)
{
    return !enabled;
}

void sdcardSpi_portInit(void)
{
    memset(&spiWorkspace, 0, sizeof(spiWorkspace));
    SDCARD_DSPIC_CS_INIT();
#ifdef AFATFS_DEBUG
    memset(&spiFinish, 0, sizeof(spiFinish));
    memset(&spiFailure, 0, sizeof(spiFailure));
    spiInterrupts = 0;
    spiRemaining = 0;
    spiElapsed = 0;
#endif
}

void sdcardSpi_chipSelect(bool selected)
{
    SDCARD_DSPIC_CS(selected);
}

void sdcardSpi_abortTransfer(void)
{
    // Do not stop another client's transfer on this shared peripheral.
    if (spiWorkspace.transferState == SPI_TRANSFER_ACTIVE) {
        uint16_t enabled = _SPI3IE;
        _SPI3IE = 0;
#ifdef AFATFS_DEBUG
        sdcardSpi_traceProgress();
#endif
        SPI3STATbits.SPIEN = 0;
        SDCARD_SPI_REMAINING = 0;
#ifdef AFATFS_DEBUG
        spiRemaining = 0;
#endif
        SDCARD_SPI_FLAGS &= ~(SDCARD_SPI_BUSY_MASK | SDCARD_SPI_ERROR_MASK | SDCARD_SPI_WAIT_MASK);
        if (SPI3STATbits.SPIRBF) {
            (void)SDCARD_DSPIC_READ();
        }
        SPI3STATbits.SPIROV = 0;
        _SPI3IF = 0;
        SPI3_set(SPI3CON1 & ~SDCARD_SPI_MODE16_MASK);
        SPI3STATbits.SPIEN = 1;
        _SPI3IE = enabled;
    }
    spiWorkspace.transferState = SPI_TRANSFER_IDLE;
    spiWorkspace.normalizeWithCrc = false;
    spiWorkspace.busAcquired = false;
}

void sdcardSpi_portEnd(void)
{
    sdcardSpi_abortTransfer();
    sdcardSpi_chipSelect(false);
    // The original SPI3 engine remains available to other clients.
}

void sdcardSpi_setClock(uint32_t frequency)
{
    (void)frequency;
    if (spiWorkspace.busAcquired || spiWorkspace.pending) {
        sdcardSpi_abortTransfer();
    }
    memset(&spiWorkspace, 0, sizeof(spiWorkspace));
    // Hardware settings are restored only after the poll acquires the bus.
}

bool sdcardSpi_acquire(uint32_t frequency)
{
    if (!frequency || spiWorkspace.transferState == SPI_TRANSFER_ACTIVE ||
        (SDCARD_SPI_FLAGS & SDCARD_SPI_BUSY_MASK) ||
        SPI3STATbits.SPITBF || SPI3STATbits.SPIRBF || SDCARD_DSPIC_OTHER_BUSY()) {
        return false;
    }
    uint32_t required = (SDCARD_DSPIC_FCY_HZ - 1) / frequency + 1;
    uint16_t best = UINT16_MAX;
    uint16_t settings = 0;
    uint16_t primary = 64;
    // PPRE: 64/16/4/1; SPRE: 8..1. Choose the fastest SCK <= requested.
    for (uint16_t code = 0; code < 4; code++) {
        for (uint16_t secondary = 1; secondary <= 8; secondary++) {
            uint16_t divisor = primary * secondary;
            if (divisor >= required && divisor < best) {
                best = divisor;
                settings = code | ((8 - secondary) << 2);
            }
        }
        primary /= 4;
    }
    if (best == UINT16_MAX) {
        return false;
    }
    SPI3_set(SDCARD_SPI_MODE0_MASTER | (settings & SDCARD_SPI_PRESCALER_MASK));
    SPI3STATbits.SPIEN = 1;
    return true;
}

uint32_t sdcardSpi_millis(void)
{
    return SDCARD_DSPIC_MILLIS();
}

uint8_t xchg_spi(uint8_t value)
{
    if (spiWorkspace.transferState == SPI_TRANSFER_ACTIVE ||
        (SDCARD_SPI_FLAGS & SDCARD_SPI_BUSY_MASK) || SDCARD_DSPIC_OTHER_BUSY()) {
        spiWorkspace.failed = true;
        return UINT8_MAX;
    }
    uint16_t enabled = _SPI3IE;
    _SPI3IE = 0;
    SPI3_set(SPI3CON1 & ~SDCARD_SPI_MODE16_MASK);
    SDCARD_SPI_FLAGS |= SDCARD_SPI_BUSY_MASK;
    SDCARD_DSPIC_WRITE(value);
    uint16_t remaining = SDCARD_SPI_CONTROL_LIMIT;
    while (!SPI3STATbits.SPIRBF && remaining) {
        remaining--;
    }
    if (!remaining || SPI3STATbits.SPIROV) {
        spiWorkspace.failed = true;
        spiWorkspace.transferState = SPI_TRANSFER_ACTIVE;
        sdcardSpi_abortTransfer();
        _SPI3IE = enabled;
        return UINT8_MAX;
    }
    uint8_t received = (uint8_t)SDCARD_DSPIC_READ();
    SDCARD_SPI_FLAGS &= ~SDCARD_SPI_BUSY_MASK;
    _SPI3IF = 0;
    _SPI3IE = enabled;
    return received;
}

bool sdcardSpi_startTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    if (!count || count > SDCARD_BLOCK_SIZE || (!transmit && !receive) ||
        spiWorkspace.transferState != SPI_TRANSFER_IDLE ||
        (SDCARD_SPI_FLAGS & SDCARD_SPI_BUSY_MASK) || SPI3STATbits.SPITBF ||
        SPI3STATbits.SPIRBF || SDCARD_DSPIC_OTHER_BUSY()) {
        return false;
    }
    // Original word TX reads native little-endian source words, so keep TX
    // in bytes to preserve wire order without modifying the caller's buffer.
    bool words = !transmit && !(count % 2) && !((uintptr_t)receive % 2);
    SPI3_set((SPI3CON1 & ~SDCARD_SPI_MODE16_MASK) | (words ? SDCARD_SPI_MODE16_MASK : 0));
    spiWorkspace.normalizeWithCrc = spiWorkspace.normalizeWithCrc && words;
    spiWorkspace.receivedCrc = count; // Idle until the wire CRC is read later.
    SDCARD_SPI_FLAGS &= ~(SDCARD_SPI_WAIT_MASK | SDCARD_SPI_ERROR_MASK);
    if (!transmit) {
        // Never pass NULL to the original SPI3_read: its fallback fills the
        // shared 64-byte SPI3_Buffer even for a 512-byte request.
        memset(receive, UINT8_MAX, count);
        transmit = receive;
    }
    spiWorkspace.transferState = SPI_TRANSFER_ACTIVE;
#ifdef AFATFS_DEBUG
    spiStarted = SDCARD_DSPIC_MICROS();
    spiRemaining = count;
#endif
    _SPI3IF = 0;
    _SPI3IE = 1;
    if (receive && transmit == receive) {
        SPI3_read((uint8_t *)transmit, count, receive, 0);
    } else {
        SPI3_write((uint8_t *)transmit, count, receive, 0);
    }
    return true;
}

int sdcardSpi_transferStatus(void)
{
    if (spiWorkspace.transferState != SPI_TRANSFER_ACTIVE) {
        return 0;
    }
#ifdef AFATFS_DEBUG
    sdcardSpi_traceProgress();
#endif
    if ((SDCARD_SPI_FLAGS & SDCARD_SPI_ERROR_MASK) || SPI3STATbits.SPIROV) {
        return -1; // Keep ACTIVE so the central failure path aborts ownership.
    }
    if (SDCARD_SPI_FLAGS & SDCARD_SPI_BUSY_MASK) {
        return 0;
    }
#ifdef AFATFS_DEBUG
    spiElapsed = SDCARD_DSPIC_MICROS() - spiStarted;
    uint32_t finished = SDCARD_DSPIC_MICROS();
#endif
    if (SPI3CON1 & SDCARD_SPI_MODE16_MASK) {
        if (!spiWorkspace.normalizeWithCrc) {
#ifdef AFATFS_DEBUG
            uint32_t started = SDCARD_DSPIC_MICROS();
#endif
            uint8_t *buffer = SPI3_rx_ptr - spiWorkspace.receivedCrc;
            for (uint16_t index = 0; index < spiWorkspace.receivedCrc; index += 2) {
                uint8_t first = buffer[index];
                buffer[index] = buffer[index + 1];
                buffer[index + 1] = first;
            }
#ifdef AFATFS_DEBUG
            spiFinish.normalizeUs += SDCARD_DSPIC_MICROS() - started;
#endif
        }
#ifdef AFATFS_DEBUG
        uint32_t started = SDCARD_DSPIC_MICROS();
#endif
        SPI3_set(SPI3CON1 & ~SDCARD_SPI_MODE16_MASK);
#ifdef AFATFS_DEBUG
        spiFinish.restoreUs += SDCARD_DSPIC_MICROS() - started;
#endif
    }
#ifdef AFATFS_DEBUG
    spiFinish.finalizeUs += SDCARD_DSPIC_MICROS() - finished;
#endif
    spiWorkspace.transferState = SPI_TRANSFER_IDLE;
    return 1;
}

void xmit_spi_multi(const uint8_t *buffer, uint16_t count)
{
    (void)sdcardSpi_startTransfer(buffer, NULL, count);
}

void rcvr_spi_multi(uint8_t *buffer, uint16_t count)
{
    (void)sdcardSpi_startTransfer(NULL, buffer, count);
}

#ifdef AFATFS_DEBUG
uint32_t sdcardSpi_micros(void)
{
    return SDCARD_DSPIC_MICROS();
}

uint32_t sdcardSpi_transferElapsed(void)
{
    return spiElapsed;
}

uint32_t sdcardSpi_interruptCount(void)
{
    return spiInterrupts;
}

const sdcardSpiFinishTrace_t *sdcardSpi_finishTrace(void)
{
    return &spiFinish;
}

const sdcardSpiFailure_t *sdcardSpi_getFailure(void)
{
    return &spiFailure;
}

void sdcardSpi_captureFailure(uint8_t protocolState)
{
    if (!spiFailure.recorded) {
        sdcardSpi_traceProgress();
        spiFailure.halError = SDCARD_SPI_FLAGS & SDCARD_SPI_ERROR_MASK;
        spiFailure.halState = spiWorkspace.transferState;
        spiFailure.statusRegister = SPI3STAT;
        spiFailure.controlRegister = SPI3CON1;
        spiFailure.interrupts = spiInterrupts;
        spiFailure.transmitRemaining = SDCARD_SPI_REMAINING;
        spiFailure.receiveRemaining = SDCARD_SPI_REMAINING;
        spiFailure.protocolState = protocolState;
        spiFailure.commandPhase = spiWorkspace.commandPhase;
        spiFailure.phase = spiWorkspace.phase;
        spiFailure.lastByte = spiWorkspace.byte;
        spiFailure.transferState = spiWorkspace.transferState;
        spiFailure.recorded = true;
    }
}
#endif
