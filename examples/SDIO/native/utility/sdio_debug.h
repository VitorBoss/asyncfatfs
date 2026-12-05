#pragma once
#ifdef AFATFS_DEBUG
#include <stdint.h>
#include <stdbool.h>

#define SD_DEBUG_COUNTER_UNAVAILABLE UINT32_MAX
#define SD_DEBUG_DMA_RX_TC 1U
#define SD_DEBUG_DMA_TX_TC 2U
typedef enum {
    SD_DEBUG_POLL = 0,
    SD_DEBUG_SD_IRQ_ENTER,
    SD_DEBUG_SD_IRQ_EXIT,
    SD_DEBUG_DMA_RX_ENTER,
    SD_DEBUG_DMA_RX_EXIT,
    SD_DEBUG_DMA_TX_ENTER,
    SD_DEBUG_DMA_TX_EXIT
} sd_debug_event_e;

// Register reads only; raw counters use 32-bit transfer units. PFCTRL starts
// from 65535 and completes on the peripheral's last-data signal, not NDTR=0.
// IDMA has no external NDTR/CNDTR: unavailable counters are explicit.
typedef struct {
    uint32_t status;
    uint32_t dataRemaining;
    uint32_t halState;
    uint32_t dmaRxCounter;
    uint32_t dmaTxCounter;
    uint32_t dmaRxState;
    uint32_t dmaTxState;
    uint8_t dmaTcFlags;
    bool halBusy : 1;
    bool externalDma : 1;
    bool dataEnd : 1;
    bool dmaRxPeripheralFlow : 1;
    bool dmaTxPeripheralFlow : 1;
    bool dat0Valid : 1;
    bool dat0High : 1;
} sd_debug_snapshot_t;

// Normalize only the active DMA direction for the current batch. DCOUNT is
// deliberately separate: FIFO contents can make wire progress lag DMA progress.
// Returns false for unavailable/stale/out-of-range samples; outputs stay untouched.
static inline bool sd_debug_dma_progress(const sd_debug_snapshot_t *snapshot, bool writing,
    uint32_t totalBytes, uint32_t *transferredBytes, uint32_t *remainingBytes)
{
    if (!snapshot || !snapshot->externalDma || !transferredBytes || !remainingBytes ||
        !totalBytes || totalBytes % 4 || totalBytes / 4 > 65535U) {
        return false;
    }
    uint32_t counter = writing ? snapshot->dmaTxCounter : snapshot->dmaRxCounter;
    if (counter > 65535U) {
        return false;
    }
    bool peripheralFlow = writing ? snapshot->dmaTxPeripheralFlow : snapshot->dmaRxPeripheralFlow;
    uint32_t words = peripheralFlow ? 65535U - counter : counter;
    if (words > totalBytes / 4) {
        return false;
    }
    uint32_t bytes = words * 4;
    *transferredBytes = peripheralFlow ? bytes : totalBytes - bytes;
    *remainingBytes = totalBytes - *transferredBytes;
    return true;
}

#ifdef __cplusplus
extern "C" {
#endif
// Optional observer, called around the existing HAL IRQ handlers. Never poll,
// print, submit I/O or change callbacks/ownership from this observer.
void sd_debug_irq_event(const void *instance, uint8_t kind, const sd_debug_snapshot_t *snapshot);
#ifdef __cplusplus
}
#endif
#endif
