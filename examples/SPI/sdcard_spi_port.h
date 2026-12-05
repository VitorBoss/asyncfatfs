#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "asyncfatfs_config.h"
#include "sdcard_standard.h"

// Board-owned C workspace shared with the interrupt transport. No HAL types
// are required by diskio.c or a future dsPIC port.
typedef struct {
    uint32_t value;
    uint16_t receivedCrc;
    uint8_t scratch[6]; // Wire command; CSD borrows idle card state during init.
    uint8_t byte;
    uint8_t commandPhase;
    uint8_t phase;
    uint8_t index;
    uint8_t responseCount;
    volatile uint8_t transferState; // Written by the board's completion/error ISR.
    bool pending : 1;
    bool release : 1;
    bool failed : 1;
    bool paced : 1;
    // Sector RX requests deferred normalization; the port clears it for 8-bit
    // fallback. Reuses a spare bit in the existing runtime flag byte.
    bool normalizeWithCrc : 1;
    bool busAcquired : 1; // Includes CS-high startup/release clocks; no extra flag byte.
} sdcardSpiWorkspace_t;
#ifdef AFATFS_DEBUG
typedef struct {
    uint32_t normalizeUs;
    uint32_t restoreUs;
    uint32_t finalizeUs;
} sdcardSpiFinishTrace_t;

typedef struct {
    uint32_t halError;
    uint32_t halState;
    uint32_t statusRegister;
    uint32_t controlRegister;
    uint32_t interrupts;
    uint16_t transmitRemaining;
    uint16_t receiveRemaining;
    uint8_t protocolState;
    uint8_t commandPhase;
    uint8_t phase;
    uint8_t lastByte;
    uint8_t transferState;
    uint8_t startResult;
    bool recorded : 1;
} sdcardSpiFailure_t;
#endif

// Platform-dependent SPI transactions, matching the transaction section of the
// supplied diskio.cpp. Implement these functions in C for the target board.
// Every port retains pointers until transferStatus completes. RX receives a
// full sector; sector TX also submits all 512 bytes without waiting. CRC work
// remains bounded to 256 bytes per poll in both directions.
// Neither path adds a sector buffer; DMA is optional on supported ports.
#ifdef __cplusplus
extern "C" {
#endif

void sdcardSpi_portInit(void);
// Select only while initializing; return false when DMA is unsupported.
bool sdcardSpi_configureDma(bool enabled);
void sdcardSpi_portEnd(void);
void sdcardSpi_setClock(uint32_t frequency);
// Restore clock, mode 0, MSB-first and 8-bit control frames before a new owner
// selects the card. Must preserve protocol workspace and report setup failures.
bool sdcardSpi_acquire(uint32_t frequency);
void sdcardSpi_chipSelect(bool selected);
// Pure shared-bus query, checked before a new transaction. True defers it to
// another poll; owned sessions/release clocks bypass it. STM32 checks port
// ownership, pending transfers, HAL state and the peripheral BSY flag.
bool spiIsBusy(void);
uint32_t sdcardSpi_millis(void);
sdcardSpiWorkspace_t *sdcardSpi_workspace(void);
bool sdcardSpi_startTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count);
// Zero while active, one after completion, minus one after a peripheral error.
int sdcardSpi_transferStatus(void);
void sdcardSpi_abortTransfer(void);
#ifdef AFATFS_DEBUG
uint32_t sdcardSpi_transferElapsed(void);
uint32_t sdcardSpi_interruptCount(void);
const sdcardSpiFinishTrace_t *sdcardSpi_finishTrace(void);
void sdcardSpi_captureFailure(uint8_t protocolState);
const sdcardSpiFailure_t *sdcardSpi_getFailure(void);
#endif
#ifdef AFATFS_DEBUG
uint32_t sdcardSpi_micros(void);
#endif
uint8_t xchg_spi(uint8_t value);
// Submit and return, just like SPI3_write/read. Buffers must stay
// valid until transferStatus completes; use startTransfer to detect rejection.
void xmit_spi_multi(const uint8_t *buffer, uint16_t count);
void rcvr_spi_multi(uint8_t *buffer, uint16_t count);

#ifdef __cplusplus
}
#endif
