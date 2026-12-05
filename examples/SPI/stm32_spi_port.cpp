// SPIClass owns the STM32 handle; the filesystem and protocol driver remain C.
#ifndef SDCARD_SPI_PORT_MODEL
#include <Arduino.h>
#include <SPI.h>
#include <cstring>
#endif
#include "sdcard_spi_port.h"

// Halfword accesses are required when the F4 SPI uses 16-bit frames.
#ifndef SDCARD_SPI_READ_WORD
#define SDCARD_SPI_READ_WORD(handle) (*reinterpret_cast<volatile uint16_t *>(&(handle)->Instance->DR))
#endif
#ifndef SDCARD_SPI_READ_BYTE
#define SDCARD_SPI_READ_BYTE(handle) (*reinterpret_cast<volatile uint8_t *>(&(handle)->Instance->DR))
#endif
#ifndef SDCARD_SPI_WRITE_BYTE
#define SDCARD_SPI_WRITE_BYTE(handle, value) (*reinterpret_cast<volatile uint8_t *>(&(handle)->Instance->DR) = (value))
#endif
// Keep buffer bookkeeping after the successor launch. This compiler-only
// barrier emits no instruction and avoids keeping buffer addresses live
// across the MMIO write (which otherwise needs a saved register on this SDK).
#ifndef SDCARD_SPI_WRITE_WORD
#define SDCARD_SPI_WRITE_WORD(handle, value) do { \
    *reinterpret_cast<volatile uint16_t *>(&(handle)->Instance->DR) = (value); \
    __COMPILER_BARRIER(); \
} while (0)
#endif
// STM32F4 interrupt transport using SPIClass::getHandle().
// Reuse the core's SPI object: a second SPIClass would allocate another handle.
static SPIClass &SD_SPI = SPI;
static sdcardSpiWorkspace_t spiWorkspace;
static void sdcardSpi_receiveWords(SPI_HandleTypeDef *handle);

enum {
    SPI_TRANSFER_IDLE,
    SPI_TRANSFER_ACTIVE,
    SPI_TRANSFER_COMPLETE,
    SPI_TRANSFER_FAILED
};

bool spiIsBusy(void)
{
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    uint32_t state = handle->State;
    // ACTIVE spans gaps between IRQs, when hardware BSY alone may be clear.
    // Ownership also covers selected streams and their CS-high release clocks.
    return spiWorkspace.busAcquired || spiWorkspace.transferState == SPI_TRANSFER_ACTIVE ||
        (state != HAL_SPI_STATE_RESET && state != HAL_SPI_STATE_READY && state != HAL_SPI_STATE_ERROR) ||
        (handle->Instance && __HAL_SPI_GET_FLAG(handle, SPI_FLAG_BSY));
}

#ifdef AFATFS_DEBUG
static uint32_t spiTraceStarted;
static uint32_t spiTraceElapsed;
static volatile uint32_t spiIrqCount;
static sdcardSpiFailure_t spiFailure;
static sdcardSpiFinishTrace_t spiFinishStudy;
#endif

static HAL_StatusTypeDef sdcardSpi_dataSize(uint32_t size)
{
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    if (handle->Init.DataSize == size && spiWorkspace.transferState != SPI_TRANSFER_FAILED) {
        return HAL_OK;
    }
    // HAL_SPI_Init disables SPE before changing DFF. Clock/mode/CS do not
    // change. Re-enable for SPIClass's synchronous one-byte control exchanges.
    uint32_t previous = handle->Init.DataSize;
    handle->Init.DataSize = size;
    HAL_StatusTypeDef result = HAL_SPI_Init(handle);
    if (result == HAL_OK) {
        __HAL_SPI_ENABLE(handle);
    } else {
        // Do not let a failed restore look like an already-restored handle.
        handle->Init.DataSize = previous;
    }
    return result;
}

#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
#include "stm32_spi_dma.inc"
#else
bool sdcardSpi_configureDma(bool enabled)
{
    return !enabled;
}
#endif

void sdcardSpi_abortTransfer(void)
{
    NVIC_DisableIRQ(SPI2_IRQn);
    HAL_StatusTypeDef restored = HAL_OK;
    if (SD_SPI.getHandle()->Instance != NULL) {
#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
        if (spiDmaLinked) {
            NVIC_DisableIRQ(DMA1_Stream3_IRQn);
            NVIC_DisableIRQ(DMA1_Stream4_IRQn);
        }
#endif
        HAL_SPI_Abort(SD_SPI.getHandle());
#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
        sdcardSpi_dmaAbort();
#endif
        restored = sdcardSpi_dataSize(SPI_DATASIZE_8BIT);
    }
    NVIC_ClearPendingIRQ(SPI2_IRQn);
    spiWorkspace.normalizeWithCrc = false;
    spiWorkspace.busAcquired = false;
    spiWorkspace.transferState = restored == HAL_OK ? SPI_TRANSFER_IDLE : SPI_TRANSFER_FAILED;
    NVIC_EnableIRQ(SPI2_IRQn);
}

void sdcardSpi_portInit(void)
{
    memset(&spiWorkspace, 0, sizeof(spiWorkspace));
#ifdef AFATFS_DEBUG
    memset(&spiFailure, 0, sizeof(spiFailure));
    spiIrqCount = 0;
    memset(&spiFinishStudy, 0, sizeof(spiFinishStudy));
#endif
    SD_SPI.setMOSI(PB15);
    SD_SPI.setMISO(PB14);
    SD_SPI.setSCLK(PC7);
    SD_SPI.setSSEL(PNUM_NOT_DEFINED);
    pinMode(PC6, OUTPUT);
    digitalWrite(PC6, HIGH);
}

void sdcardSpi_portEnd(void)
{
    sdcardSpi_abortTransfer();
    NVIC_DisableIRQ(SPI2_IRQn);
#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
    sdcardSpi_dmaEnd();
#endif
    if (SD_SPI.getHandle()->Instance != NULL) {
        SD_SPI.end();
    }
}

void sdcardSpi_setClock(uint32_t frequency)
{
    // Prepare at initialization/CSD boundaries. Hardware setup waits for bus
    // acquisition so another selected device keeps its current configuration.
    (void)frequency;
    if (spiWorkspace.busAcquired || spiWorkspace.pending) {
        sdcardSpi_abortTransfer();
    }
    memset(&spiWorkspace, 0, sizeof(spiWorkspace));
}

// Included after SD_SPI is defined in either STM32 port configuration.
bool sdcardSpi_acquire(uint32_t frequency)
{
    NVIC_DisableIRQ(SPI2_IRQn);
    SD_SPI.beginTransaction(SPISettings(frequency, MSBFIRST, SPI_MODE0));
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    // SPIClass caches settings; another object can change the same peripheral
    // without changing that cache. Reapply the required HAL configuration.
    handle->Init.DataSize = SPI_DATASIZE_8BIT;
    handle->Init.CLKPolarity = SPI_POLARITY_LOW;
    handle->Init.CLKPhase = SPI_PHASE_1EDGE;
    handle->Init.FirstBit = SPI_FIRSTBIT_MSB;
    // SD CRC is checked in software; HAL must not append an extra hardware
    // CRC receive element to the one-word discard sink used by sector TX.
    handle->Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    // SPI2 is clocked by APB1 on this STM32F4 board. Match SPIClass's rule:
    // choose the fastest power-of-two divisor not exceeding the requested SCK.
    uint32_t clock = HAL_RCC_GetPCLK1Freq() / 2;
    uint32_t prescaler = SPI_BAUDRATEPRESCALER_2;
    while (clock > frequency && prescaler < SPI_BAUDRATEPRESCALER_256) {
        clock /= 2;
        prescaler += SPI_CR1_BR_0;
    }
    handle->Init.BaudRatePrescaler = prescaler;
    HAL_StatusTypeDef result = HAL_SPI_Init(handle);
    if (result == HAL_OK) {
        __HAL_SPI_ENABLE(handle);
    }
    NVIC_SetPriority(SPI2_IRQn, 5);
    NVIC_ClearPendingIRQ(SPI2_IRQn);
    NVIC_EnableIRQ(SPI2_IRQn);
    return result == HAL_OK;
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
uint32_t sdcardSpi_micros(void)
{
    return micros();
}

uint32_t sdcardSpi_transferElapsed(void)
{
    return spiTraceElapsed;
}

uint32_t sdcardSpi_interruptCount(void)
{
    return spiIrqCount;
}

const sdcardSpiFinishTrace_t *sdcardSpi_finishTrace(void)
{
    return &spiFinishStudy;
}

void sdcardSpi_captureFailure(uint8_t protocolState)
{
    if (spiFailure.recorded) {
        return;
    }
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    spiFailure.halError = handle->ErrorCode;
    spiFailure.halState = handle->State;
    if (handle->Instance) {
        spiFailure.statusRegister = handle->Instance->SR;
        spiFailure.controlRegister = handle->Instance->CR2;
    }
    spiFailure.interrupts = spiIrqCount;
    spiFailure.transmitRemaining = handle->TxXferCount;
    spiFailure.receiveRemaining = handle->RxXferCount;
    if (handle->Instance && spiWorkspace.paced && handle->RxISR == sdcardSpi_receiveWords &&
        !(handle->Instance->CR2 & SPI_IT_TXE)) {
        // The RX destination and its last-slot boundary are authoritative
        // until the deferred HAL counters are restored for the final RX.
        spiFailure.transmitRemaining = (handle->pTxBuffPtr - handle->pRxBuffPtr) / sizeof(uint16_t);
        spiFailure.receiveRemaining = spiFailure.transmitRemaining + 1;
    }
    spiFailure.protocolState = protocolState;
    spiFailure.commandPhase = spiWorkspace.commandPhase;
    spiFailure.phase = spiWorkspace.phase;
    spiFailure.lastByte = spiWorkspace.byte;
    spiFailure.transferState = spiWorkspace.transferState;
    spiFailure.recorded = true;
}

const sdcardSpiFailure_t *sdcardSpi_getFailure(void)
{
    return &spiFailure;
}
#endif

sdcardSpiWorkspace_t *sdcardSpi_workspace(void)
{
    return &spiWorkspace;
}

uint8_t xchg_spi(uint8_t value)
{
    // Control exchanges run only outside an in-flight HAL buffer transfer.
    return SD_SPI.transfer(value);
}

// HAL normally allows TX to run ahead of RX. At high SCK, another interrupt
// can then delay draining two received bytes and overrun the F4's single RX DR.
// Mask TXE before HAL writes one element. The RX continuation sends its successor
// directly after consuming RX; no separate TXE interrupt is required.
static void sdcardSpi_pacedTransmit(SPI_HandleTypeDef *handle)
{
    void (*transmit)(SPI_HandleTypeDef *handle);
    static_assert(sizeof(transmit) <= sizeof(spiWorkspace.scratch), "TX ISR must fit command scratch.");
    memcpy(&transmit, spiWorkspace.scratch, sizeof(transmit));
    __HAL_SPI_DISABLE_IT(handle, SPI_IT_TXE);
    transmit(handle);
}

static void sdcardSpi_transmitDummyWord(SPI_HandleTypeDef *handle)
{
    SDCARD_SPI_WRITE_WORD(handle, UINT16_MAX);
    // After the first launch, dummy TX has no source to advance. Reuse its
    // pointer as the last RX destination, avoiding a counter update per word.
    handle->pTxBuffPtr = handle->pRxBuffPtr + (handle->RxXferSize - 1) * sizeof(uint16_t);
    handle->TxXferCount--;
}

// Keep HAL's final bookkeeping out of the per-word dispatcher. GCC tail-calls
// this leaf only at the last-slot boundary, without retaining a stack frame.
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void sdcardSpi_finishDummyRead(SPI_HandleTypeDef *handle)
{
    handle->TxXferCount = 0;
    handle->RxXferCount = 1;
    handle->pTxBuffPtr = handle->pRxBuffPtr + sizeof(uint16_t);
    memcpy(&handle->RxISR, &spiWorkspace.value, sizeof(handle->RxISR));
}

static void sdcardSpi_receiveWords(SPI_HandleTypeDef *handle)
{
    // Only aligned dummy RX uses words. Drain DR before clocking its
    // successor: IRQ latency cannot leave two words pending in RX DR.
    // Start the successor immediately after draining RX. Its wire time can
    // overlap the bookkeeping below; the same IRQ cannot preempt itself and
    // no further TX is issued until this successor has been drained.
    uint16_t received = SDCARD_SPI_READ_WORD(handle);
    SDCARD_SPI_WRITE_WORD(handle, UINT16_MAX);
    uint8_t *buffer = handle->pRxBuffPtr;
    memcpy(buffer, &received, sizeof(received));
    buffer += sizeof(received);
    handle->pRxBuffPtr = buffer;
    if (buffer == handle->pTxBuffPtr) {
        sdcardSpi_finishDummyRead(handle);
    }
}

static void sdcardSpi_receiveAndTransmit(SPI_HandleTypeDef *handle)
{
    void (*receive)(SPI_HandleTypeDef *handle);
    static_assert(sizeof(receive) <= sizeof(spiWorkspace.value), "RX ISR must fit idle protocol value.");
    memcpy(&receive, &spiWorkspace.value, sizeof(receive));
    // Installed only while more than one RX element remains. This call cannot
    // finish the transfer, release its buffer or invoke the completion callback.
    receive(handle);
    if (handle->RxXferCount == 1) {
        // The last RX must close through HAL directly, outside this continuation.
        memcpy(&handle->RxISR, &spiWorkspace.value, sizeof(handle->RxISR));
    }
    // RX has been drained; TxXferCount == RxXferCount > 0. TXE was masked by
    // the first TX. Avoid an extra indirect call and CR2 update per element.
    void (*transmit)(SPI_HandleTypeDef *handle);
    memcpy(&transmit, spiWorkspace.scratch, sizeof(transmit));
    transmit(handle);
}

static void sdcardSpi_transmitWord(SPI_HandleTypeDef *handle)
{
    // Byte buffer order is the wire order. Reverse only the register value,
    // never the retained source; memcpy also permits an unaligned source.
    uint16_t value;
    memcpy(&value, handle->pTxBuffPtr, sizeof(value));
    SDCARD_SPI_WRITE_WORD(handle, static_cast<uint16_t>(__REV16(value)));
    handle->pTxBuffPtr += sizeof(value);
    handle->TxXferCount--;
}

static void sdcardSpi_receiveAndTransmitDiscardWords(SPI_HandleTypeDef *handle)
{
    // A successor is clocked only after RX has been drained. Even a delayed
    // IRQ cannot overrun DR. The last word closes via the original HAL RX ISR.
    (void)SDCARD_SPI_READ_WORD(handle);
    uint16_t value;
    memcpy(&value, handle->pTxBuffPtr, sizeof(value));
    SDCARD_SPI_WRITE_WORD(handle, static_cast<uint16_t>(__REV16(value)));
    handle->pTxBuffPtr += sizeof(value);
    uint16_t remaining = handle->RxXferCount - 1;
    handle->RxXferCount = remaining;
    // One successor is now in flight; derive TX rather than loading a second
    // volatile counter. This handler cannot complete or release the buffer.
    handle->TxXferCount = remaining - 1;
    if (remaining == 1) {
        memcpy(&handle->RxISR, &spiWorkspace.value, sizeof(handle->RxISR));
    }
}

// Keep one setup frame; the compatibility entry points can tail-call it.
#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool sdcardSpi_startTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    if (!count || spiWorkspace.transferState != SPI_TRANSFER_IDLE) {
        return false;
    }
    NVIC_DisableIRQ(SPI2_IRQn);
    spiWorkspace.paced = false;
#ifdef AFATFS_DEBUG
    spiTraceStarted = micros();
#endif
    spiWorkspace.transferState = SPI_TRANSFER_ACTIVE;
#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
    if (spiDmaEnabled && count == SDCARD_BLOCK_SIZE && (!transmit || !receive)) {
        spiWorkspace.normalizeWithCrc = false;
        HAL_StatusTypeDef result = sdcardSpi_dataSize(SPI_DATASIZE_8BIT);
        if (result == HAL_OK) {
            result = sdcardSpi_dmaStart(transmit, receive, count);
        }
        if (result != HAL_OK) {
            spiWorkspace.transferState = SPI_TRANSFER_FAILED;
        }
        NVIC_EnableIRQ(SPI2_IRQn);
        return result == HAL_OK;
    }
#endif
    // Sector TX borrows an existing aligned halfword as its final RX sink;
    // commands and explicit full duplex retain their original 8-bit path.
    bool words = (transmit && !receive && count == SDCARD_BLOCK_SIZE) ||
        (!transmit && receive && !(count % sizeof(uint16_t)) &&
        !(reinterpret_cast<uintptr_t>(receive) % alignof(uint16_t)));
    spiWorkspace.normalizeWithCrc = spiWorkspace.normalizeWithCrc && words && !transmit;
    uint16_t elements = words ? count / sizeof(uint16_t) : count;
    HAL_StatusTypeDef result = sdcardSpi_dataSize(words ? SPI_DATASIZE_16BIT : SPI_DATASIZE_8BIT);
    // Sector TX can reuse idle protocol scratch for ISR pointers. Commands
    // still reside in scratch, so their short TX path must not overwrite it.
    bool discardReceive = transmit && !receive && count == SDCARD_BLOCK_SIZE;
    if (discardReceive) {
        receive = reinterpret_cast<uint8_t *>(&spiWorkspace.receivedCrc);
    }
    if (result == HAL_OK && receive) {
        if (!transmit) {
            // HAL master receive uses the same buffer for dummy TX and RX.
            // The caller already owns this cache page; no dummy buffer needed.
            if (SD_SPI.getHandle()->Init.DataSize != SPI_DATASIZE_16BIT || elements == 1) {
                memset(receive, 0xFF, count);
            }
            transmit = receive;
        }
        result = HAL_SPI_TransmitReceive_IT(SD_SPI.getHandle(), transmit, receive, elements);
        if (result == HAL_OK && elements > 1) {
            // Payload/CSD follows a completed command. Short command TX never
            // borrows this scratch while its packet is still being transmitted.
            SPI_HandleTypeDef *handle = SD_SPI.getHandle();
            if (discardReceive) {
                handle->TxISR = sdcardSpi_transmitWord;
            } else if (handle->Init.DataSize == SPI_DATASIZE_16BIT) {
                handle->TxISR = sdcardSpi_transmitDummyWord;
            }
            memcpy(spiWorkspace.scratch, &handle->TxISR, sizeof(handle->TxISR));
            // value is used for OCR/CMD8 or debug command timing only before
            // payload/CSD RX begins. Preserve the RX handler without new RAM.
            memcpy(&spiWorkspace.value, &handle->RxISR, sizeof(handle->RxISR));
            spiWorkspace.paced = true;
            handle->TxISR = sdcardSpi_pacedTransmit;
            handle->RxISR = discardReceive ? sdcardSpi_receiveAndTransmitDiscardWords
                : handle->Init.DataSize == SPI_DATASIZE_16BIT ? sdcardSpi_receiveWords : sdcardSpi_receiveAndTransmit;
        }
    } else if (result == HAL_OK) {
        result = HAL_SPI_Transmit_IT(SD_SPI.getHandle(), transmit, count);
    }
#ifdef AFATFS_DEBUG
    spiFailure.startResult = static_cast<uint8_t>(result);
#endif
    if (result != HAL_OK) {
        spiWorkspace.transferState = SPI_TRANSFER_FAILED;
        NVIC_EnableIRQ(SPI2_IRQn);
        return false;
    }
    NVIC_EnableIRQ(SPI2_IRQn);
    return true;
}

void xmit_spi_multi(const uint8_t *buffer, uint16_t count)
{
    // SPI3_write contract: submit and return, keeping the source alive until
    // transferStatus reports completion. No card protocol or callback here.
    (void)sdcardSpi_startTransfer(buffer, NULL, count);
}

void rcvr_spi_multi(uint8_t *buffer, uint16_t count)
{
    // SPI3_read contract: receive in place; completion is interrupt-driven.
    (void)sdcardSpi_startTransfer(NULL, buffer, count);
}

static void sdcardSpi_transferComplete(SPI_HandleTypeDef *handle)
{
    if (handle == SD_SPI.getHandle()) {
#ifdef AFATFS_DEBUG
        spiTraceElapsed = micros() - spiTraceStarted;
#endif
        spiWorkspace.transferState = SPI_TRANSFER_COMPLETE;
    }
}

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *handle)
{
    sdcardSpi_transferComplete(handle);
}

void HAL_SPI_RxCpltCallback(SPI_HandleTypeDef *handle)
{
    sdcardSpi_transferComplete(handle);
}

void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef *handle)
{
    sdcardSpi_transferComplete(handle);
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *handle)
{
    if (handle == SD_SPI.getHandle()) {
        spiWorkspace.transferState = SPI_TRANSFER_FAILED;
    }
}

extern "C" void SPI2_IRQHandler(void)
{
#ifdef AFATFS_DEBUG
    spiIrqCount++;
#endif
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    // Only nonfinal dummy RX or sector TX words bypass the HAL dispatcher.
    // RxISR is restored before the last word; RXNEIE also excludes aborted
    // transfers. Keep error flags and every other IRQ on the HAL path.
    uint32_t status = handle->Instance->SR;
    if ((status & (SPI_FLAG_RXNE | SPI_FLAG_OVR | SPI_FLAG_MODF | SPI_FLAG_FRE)) == SPI_FLAG_RXNE &&
        (handle->Instance->CR2 & SPI_IT_RXNE)) {
        if (handle->RxISR == sdcardSpi_receiveWords) {
            sdcardSpi_receiveWords(handle);
            return;
        }
        if (handle->RxISR == sdcardSpi_receiveAndTransmitDiscardWords) {
            sdcardSpi_receiveAndTransmitDiscardWords(handle);
            return;
        }
    }
    HAL_SPI_IRQHandler(handle);
}

int sdcardSpi_transferStatus(void)
{
    if (spiWorkspace.transferState == SPI_TRANSFER_COMPLETE) {
#if defined(STM32F4xx) || defined(SDCARD_SPI_DMA_MODEL)
        if (spiDmaLinked && (HAL_DMA_GetState(&spiDmaReceive) == HAL_DMA_STATE_BUSY ||
            HAL_DMA_GetState(&spiDmaTransmit) == HAL_DMA_STATE_BUSY)) {
            return 0;
        }
#endif
#ifdef AFATFS_DEBUG
        uint32_t finishStarted = micros();
#endif
        SPI_HandleTypeDef *handle = SD_SPI.getHandle();
        if (handle->Init.DataSize == SPI_DATASIZE_16BIT) {
            // MSB-first on wire becomes a little-endian uint16_t in RAM.
            // Sector RX defers this pass to the driver's bounded CRC loop.
            // Other RX callers (including CSD) retain normalized bytes. Sector
            // TX only writes its final RX word to the existing discard sink.
            if (!spiWorkspace.normalizeWithCrc &&
                handle->pRxBuffPtr != reinterpret_cast<uint8_t *>(&spiWorkspace.receivedCrc) + sizeof(uint16_t)) {
#ifdef AFATFS_DEBUG
                uint32_t normalizeStarted = micros();
#endif
                uint8_t *buffer = handle->pRxBuffPtr - handle->RxXferSize * sizeof(uint16_t);
                for (uint16_t index = 0; index < handle->RxXferSize; index++) {
                    uint16_t value;
                    memcpy(&value, buffer, sizeof(value));
                    value = static_cast<uint16_t>(__REV16(value));
                    memcpy(buffer, &value, sizeof(value));
                    buffer += sizeof(value);
                }
#ifdef AFATFS_DEBUG
                spiFinishStudy.normalizeUs += micros() - normalizeStarted;
#endif
            }
#ifdef AFATFS_DEBUG
            uint32_t restoreStarted = micros();
#endif
            if (sdcardSpi_dataSize(SPI_DATASIZE_8BIT) != HAL_OK) {
#ifdef AFATFS_DEBUG
                spiFinishStudy.restoreUs += micros() - restoreStarted;
                spiFinishStudy.finalizeUs += micros() - finishStarted;
#endif
                spiWorkspace.transferState = SPI_TRANSFER_FAILED;
                return -1;
            }
#ifdef AFATFS_DEBUG
            spiFinishStudy.restoreUs += micros() - restoreStarted;
#endif
        }
#ifdef AFATFS_DEBUG
        spiFinishStudy.finalizeUs += micros() - finishStarted;
#endif
        spiWorkspace.transferState = SPI_TRANSFER_IDLE;
        return 1;
    }
    return spiWorkspace.transferState == SPI_TRANSFER_FAILED ? -1 : 0;
}

