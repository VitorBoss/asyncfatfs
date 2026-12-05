// Exercise the real port with a delayed HAL stub, without STM32 MMIO access.
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "../examples/SPI/sdcard_spi_port.h"

typedef struct {
    uint32_t SR;
    uint32_t CR2;
    unsigned inFlight;
    uint16_t incoming;
    bool enabled;
} SPI_TypeDef;
typedef struct DMA_HandleTypeDef DMA_HandleTypeDef;
typedef struct SPI_HandleTypeDef SPI_HandleTypeDef;
struct SPI_HandleTypeDef {
    SPI_TypeDef *Instance;
    DMA_HandleTypeDef *hdmarx;
    DMA_HandleTypeDef *hdmatx;
    uint32_t configuration;
    struct {
        uint32_t DataSize;
        uint32_t CLKPolarity;
        uint32_t CLKPhase;
        uint32_t FirstBit;
        uint32_t BaudRatePrescaler;
        uint32_t CRCCalculation;
    } Init;
    const uint8_t *pTxBuffPtr;
    uint8_t *pRxBuffPtr;
    uint16_t count;
    unsigned State;
    uint32_t ErrorCode;
    uint16_t TxXferCount;
    uint16_t RxXferCount;
    uint16_t RxXferSize;
    void (*TxISR)(SPI_HandleTypeDef *handle);
    void (*RxISR)(SPI_HandleTypeDef *handle);
};
typedef struct {
    SPI_HandleTypeDef handle;
    SPI_TypeDef *spi;
    uint32_t pin_miso;
    uint32_t pin_mosi;
    uint32_t pin_sclk;
    uint32_t pin_ssel;
} spi_t;
typedef enum {
    HAL_OK,
    HAL_ERROR
} HAL_StatusTypeDef;

enum {
    PB15 = 15,
    PB14 = 14,
    PC7 = 39,
    PC6 = 38,
    NC = 0,
    OUTPUT = 1,
    LOW = 0,
    HIGH = 1,
    SPI2_IRQn = 36,
    HAL_SPI_STATE_RESET = 0,
    HAL_SPI_STATE_READY = 1,
    HAL_SPI_STATE_BUSY = 2,
    HAL_SPI_STATE_BUSY_TX = 3,
    HAL_SPI_STATE_BUSY_RX = 4,
    HAL_SPI_STATE_BUSY_TX_RX = 5,
    HAL_SPI_STATE_ERROR = 6,
    HAL_SPI_STATE_ABORT = 7,
    SPI_MODE0_C = 0,
    SPI_CONTROLLER_C = 0,
    PNUM_NOT_DEFINED = NC,
    MSBFIRST = 1,
    SPI_MODE0 = 0,
    SPI_IT_TXE = 2,
    SPI_IT_RXNE = 32,
    SPI_FLAG_RXNE = 1,
    SPI_FLAG_OVR = 64,
    SPI_FLAG_BSY = 128,
    SPI_FLAG_MODF = 16,
    SPI_FLAG_FRE = 256,
    HAL_SPI_ERROR_OVR = 4,
    SPI_DATASIZE_8BIT = 0,
    SPI_POLARITY_LOW = 0,
    SPI_PHASE_1EDGE = 0,
    SPI_FIRSTBIT_MSB = 0,
    SPI_CRCCALCULATION_DISABLE = 0,
    SPI_BAUDRATEPRESCALER_2 = 0,
    SPI_BAUDRATEPRESCALER_256 = 56,
    SPI_CR1_BR_0 = 8,
    SPI_DATASIZE_16BIT = 16
};
#define __HAL_SPI_ENABLE(handle) ((handle)->Instance->enabled = true)
#define __HAL_SPI_DISABLE_IT(handle, mask) ((handle)->Instance->CR2 &= ~(mask))
#define __HAL_SPI_ENABLE_IT(handle, mask) ((handle)->Instance->CR2 |= (mask))
#define __HAL_SPI_GET_FLAG(handle, mask) (((handle)->Instance->SR & (mask)) != 0)
static SPI_TypeDef peripheral;
static bool selected;
static bool interruptEnabled;
static bool rejectStart;
static unsigned clockChanges;
static uint32_t fakeClock;
static unsigned aborts;
static unsigned frameChanges;
static bool rejectFrameChange;
static bool streamInput;
static unsigned wireIndex;
static unsigned genericReceives;
static unsigned genericTransmits;
static unsigned genericDispatches;
static bool captureTransmit;
static unsigned capturedTransmitCount;
static uint32_t HAL_RCC_GetPCLK1Freq(void)
{
    return 40000000;
}
static uint8_t *wordReceivePointer;
static uint16_t wordReceiveRemaining;
static uint8_t wireByte(unsigned index)
{
    return static_cast<uint8_t>(index * 13 + 7);
}
static uint32_t __REV16(uint32_t value)
{
    return ((value & 0x00FF00FFU) << 8) | ((value & 0xFF00FF00U) >> 8);
}

static uint32_t digitalPinToPinName(uint32_t pin)
{
    return pin;
}
static void pinMode(uint32_t pin, unsigned mode)
{
    assert(pin == PC6 && mode == OUTPUT);
}
static void digitalWrite(uint32_t pin, unsigned value)
{
    assert(pin == PC6);
    selected = value == LOW;
}
static void NVIC_DisableIRQ(unsigned interrupt)
{
    assert(interrupt == SPI2_IRQn || interrupt == 13 || interrupt == 14);
    if (interrupt != SPI2_IRQn) {
        return;
    }
    interruptEnabled = false;
}
static void NVIC_EnableIRQ(unsigned interrupt)
{
    assert(interrupt == SPI2_IRQn || interrupt == 13 || interrupt == 14);
    if (interrupt != SPI2_IRQn) {
        return;
    }
    interruptEnabled = true;
}
static void NVIC_ClearPendingIRQ(unsigned interrupt)
{
    assert(interrupt == SPI2_IRQn || interrupt == 13 || interrupt == 14);
    if (interrupt != SPI2_IRQn) {
        return;
    }
}
static void NVIC_SetPriority(unsigned interrupt, unsigned priority)
{
    assert((interrupt == SPI2_IRQn || interrupt == 13 || interrupt == 14) && priority == 5);
}
static uint32_t millis(void)
{
    return fakeClock++;
}
static uint32_t micros(void)
{
    return fakeClock++;
}
static void spi_init(spi_t *object, uint32_t frequency, unsigned mode, bool msb, unsigned controller)
{
    assert(mode == SPI_MODE0_C && msb && controller == SPI_CONTROLLER_C);
    assert(object->pin_mosi == PB15 && object->pin_miso == PB14 && object->pin_sclk == PC7);
    assert(frequency == 400000 || frequency == 20000000);
    object->handle.Instance = &peripheral;
    object->handle.configuration = 0x12345678;
    object->spi = &peripheral;
    object->handle.Init.DataSize = SPI_DATASIZE_8BIT;
    peripheral.enabled = true;
    clockChanges++;
}
static HAL_StatusTypeDef HAL_SPI_Init(SPI_HandleTypeDef *handle)
{
    assert(!handle->count);
    handle->Instance->enabled = false;
    frameChanges++;
    return rejectFrameChange ? HAL_ERROR : HAL_OK;
}

static HAL_StatusTypeDef HAL_SPI_Abort(SPI_HandleTypeDef *handle)
{
    handle->count = 0;
    handle->Instance->CR2 = 0;
    handle->Instance->SR = SPI_IT_TXE;
    handle->Instance->inFlight = 0;
    aborts++;
    return HAL_OK;
}
static HAL_StatusTypeDef HAL_SPI_DeInit(SPI_HandleTypeDef *handle)
{
    handle->Instance = NULL;
    return HAL_OK;
}
static void mockTransmit(SPI_HandleTypeDef *handle)
{
    genericTransmits++;
    assert(handle->TxXferCount);
    if (captureTransmit) {
        assert(*handle->pTxBuffPtr == static_cast<uint8_t>(capturedTransmitCount * 13 + 7));
        capturedTransmitCount++;
    }
    if (streamInput) {
        assert(*handle->pTxBuffPtr == 0xFF);
    }
    uint8_t first = streamInput ? wireByte(wireIndex++) : static_cast<uint8_t>(*handle->pTxBuffPtr ^ 0xFF);
    handle->pTxBuffPtr++;
    handle->Instance->incoming = first;
    if (handle->Init.DataSize == SPI_DATASIZE_16BIT) {
        if (streamInput) {
            assert(*handle->pTxBuffPtr == 0xFF);
        }
        uint8_t second = streamInput ? wireByte(wireIndex++) : static_cast<uint8_t>(*handle->pTxBuffPtr ^ 0xFF);
        handle->pTxBuffPtr++;
        // Peripheral receives MSB first; storing DR as uint16_t reverses bytes
        // in a little-endian buffer until the real port normalizes them.
        handle->Instance->incoming = static_cast<uint16_t>((first << 8) | second);
    }
    handle->Instance->inFlight++;
    handle->TxXferCount--;
    if (!handle->TxXferCount) {
        __HAL_SPI_DISABLE_IT(handle, SPI_IT_TXE);
    }
}

static void advancePeripheral(SPI_HandleTypeDef *handle)
{
    if (handle->Instance->inFlight && (!(handle->Instance->CR2 & SPI_IT_TXE) || handle->Instance->inFlight > 1)) {
        handle->Instance->SR |= SPI_FLAG_RXNE;
    }
    if (handle->Instance->inFlight > 1) {
        handle->Instance->SR |= SPI_FLAG_OVR;
    }
}

static void mockReceive(SPI_HandleTypeDef *handle);

static HAL_StatusTypeDef HAL_SPI_TransmitReceive_IT(SPI_HandleTypeDef *handle,
    const uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    assert(handle->configuration == 0x12345678 && handle->Instance == &peripheral);
    if (rejectStart) {
        return HAL_ERROR;
    }
    assert(!handle->count);
    handle->pTxBuffPtr = transmit;
    handle->pRxBuffPtr = receive;
    handle->count = count;
    handle->TxXferCount = count;
    handle->RxXferCount = count;
    handle->RxXferSize = count;
    handle->TxISR = mockTransmit;
    handle->RxISR = mockReceive;
    handle->ErrorCode = 0;
    handle->Instance->SR = SPI_IT_TXE;
    handle->Instance->CR2 = SPI_IT_TXE | SPI_IT_RXNE;
    handle->Instance->inFlight = 0;
    return HAL_OK;
}
static HAL_StatusTypeDef HAL_SPI_Transmit_IT(SPI_HandleTypeDef *handle, const uint8_t *transmit, uint16_t count)
{
    return HAL_SPI_TransmitReceive_IT(handle, transmit, NULL, count);
}
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *handle);
void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef *handle);
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *handle);
static void mockReceive(SPI_HandleTypeDef *handle)
{
    genericReceives++;
    assert(handle->RxXferCount && handle->Instance->inFlight == 1);
    if (handle->Init.DataSize == SPI_DATASIZE_16BIT) {
        memcpy(handle->pRxBuffPtr, &handle->Instance->incoming, sizeof(uint16_t));
        handle->pRxBuffPtr += sizeof(uint16_t);
    } else {
        *handle->pRxBuffPtr++ = static_cast<uint8_t>(handle->Instance->incoming);
    }
    handle->Instance->SR &= ~SPI_FLAG_RXNE;
    handle->Instance->inFlight = 0;
    if (!--handle->RxXferCount) {
        // Final HAL close must bypass the joined continuation and its frame.
        assert(handle->RxISR == mockReceive);
        assert(handle->TxXferCount == 0);
        handle->count = 0;
        HAL_SPI_TxRxCpltCallback(handle);
    }
}

static void HAL_SPI_IRQHandler(SPI_HandleTypeDef *handle)
{
    genericDispatches++;
    assert(interruptEnabled && handle->count);
    if (!handle->pRxBuffPtr) {
        handle->count = 0;
        HAL_SPI_TxCpltCallback(handle);
    } else if (handle->Instance->SR & (SPI_FLAG_OVR | SPI_FLAG_MODF | SPI_FLAG_FRE)) {
        handle->ErrorCode = HAL_SPI_ERROR_OVR;
        handle->count = 0;
        HAL_SPI_ErrorCallback(handle);
    } else if ((handle->Instance->SR & SPI_FLAG_RXNE) && (handle->Instance->CR2 & SPI_IT_RXNE)) {
        handle->RxISR(handle);
    } else if (handle->Instance->CR2 & SPI_IT_TXE) {
        handle->TxISR(handle);
    }
}

class SPISettings {
  public:
    uint32_t frequency;
    SPISettings(uint32_t requested, unsigned order, unsigned mode) : frequency(requested)
    {
        assert(order == MSBFIRST && mode == SPI_MODE0);
    }
};

class SPIClass {
    spi_t instance = {};
    uint32_t cachedFrequency = 0;
  public:
    SPI_HandleTypeDef *getHandle()
    {
        return &instance.handle;
    }
    void setMOSI(unsigned pin)
    {
        instance.pin_mosi = pin;
    }
    void setMISO(unsigned pin)
    {
        instance.pin_miso = pin;
    }
    void setSCLK(unsigned pin)
    {
        instance.pin_sclk = pin;
    }
    void setSSEL(unsigned pin)
    {
        instance.pin_ssel = pin;
    }
    uint8_t transfer(uint8_t value)
    {
        assert(!instance.handle.count);
        assert(instance.handle.Init.DataSize == SPI_DATASIZE_8BIT && peripheral.enabled);
        return value ^ 0xFF;
    }
    void beginTransaction(SPISettings settings)
    {
        if (cachedFrequency != settings.frequency || !instance.handle.Instance) {
            spi_init(&instance, settings.frequency, SPI_MODE0_C, true, SPI_CONTROLLER_C);
            cachedFrequency = settings.frequency;
        }
    }
    void end()
    {
        HAL_SPI_DeInit(getHandle());
    }
};
static SPIClass SPI;

static uint16_t mockReadWord(SPI_HandleTypeDef *handle)
{
    assert(handle->Init.DataSize == SPI_DATASIZE_16BIT);
    assert(handle->Instance->inFlight == 1);
    handle->Instance->SR &= ~SPI_FLAG_RXNE;
    handle->Instance->inFlight = 0;
    wordReceivePointer = handle->pRxBuffPtr;
    wordReceiveRemaining = handle->RxXferCount;
    return handle->Instance->incoming;
}

static void mockWriteWord(SPI_HandleTypeDef *handle, uint16_t value)
{
    if (captureTransmit) {
        assert((value >> 8) == static_cast<uint8_t>(capturedTransmitCount * 13 + 7));
        capturedTransmitCount++;
        assert((value & 0xFF) == static_cast<uint8_t>(capturedTransmitCount * 13 + 7));
        capturedTransmitCount++;
    } else if (streamInput) {
        assert(value == UINT16_MAX);
    }
    assert(handle->Instance->inFlight == 0);
    assert(!(handle->Instance->CR2 & SPI_IT_TXE));
    // Successor starts before buffer/counter bookkeeping. Complete it now
    // to model RXNE arriving while the current SPI IRQ still owns the CPU.
    if (streamInput && handle->TxXferCount != handle->RxXferCount) {
        assert(handle->pRxBuffPtr == wordReceivePointer);
        assert(handle->RxXferCount == wordReceiveRemaining);
    }
    uint8_t first = streamInput ? wireByte(wireIndex++) : 0;
    uint8_t second = streamInput ? wireByte(wireIndex++) : 0;
    handle->Instance->incoming = static_cast<uint16_t>((first << 8) | second);
    handle->Instance->inFlight = 1;
    advancePeripheral(handle);
}

#define SDCARD_SPI_READ_WORD(handle) mockReadWord(handle)
static uint8_t mockReadByte(SPI_HandleTypeDef *handle)
{
    assert(handle->Init.DataSize == SPI_DATASIZE_8BIT && handle->Instance->inFlight == 1);
    handle->Instance->SR &= ~SPI_FLAG_RXNE;
    handle->Instance->inFlight = 0;
    return static_cast<uint8_t>(handle->Instance->incoming);
}
#define SDCARD_SPI_READ_BYTE(handle) mockReadByte(handle)
static void mockWriteByte(SPI_HandleTypeDef *handle, uint8_t value)
{
    assert(handle->Init.DataSize == SPI_DATASIZE_8BIT && handle->Instance->inFlight == 0);
    assert(!(handle->Instance->CR2 & SPI_IT_TXE));
    if (captureTransmit) {
        assert(value == static_cast<uint8_t>(capturedTransmitCount * 13 + 7));
        capturedTransmitCount++;
    }
    handle->Instance->incoming = static_cast<uint8_t>(value ^ 0xFF);
    handle->Instance->inFlight = 1;
    advancePeripheral(handle);
}
#define SDCARD_SPI_WRITE_BYTE(handle, value) mockWriteByte(handle, value)
#define SDCARD_SPI_WRITE_WORD(handle, value) mockWriteWord(handle, value)
#include "stm32_spi_dma_model.inc"
#define SDCARD_SPI_DMA_MODEL 1
#define SDCARD_SPI_PORT_MODEL 1
#include "../examples/SPI/stm32_spi_port.cpp"

static unsigned finishInterrupts(unsigned delay = 1)
{
    for (unsigned retry = 0; ; retry++) {
        assert(retry < 10000);
        for (unsigned pause = 0; pause < delay; pause++) {
            assert(spiIsBusy());
            advancePeripheral(SD_SPI.getHandle());
            assert(SD_SPI.getHandle()->Instance->inFlight <= 1);
            if (SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_16BIT &&
                SD_SPI.getHandle()->Instance->inFlight == 1) {
                if (SD_SPI.getHandle()->RxISR == sdcardSpi_receiveWords) {
                    assert(SD_SPI.getHandle()->RxXferCount == SD_SPI.getHandle()->RxXferSize);
                    assert(SD_SPI.getHandle()->TxXferCount + 1 == SD_SPI.getHandle()->RxXferSize);
                    assert(SD_SPI.getHandle()->pRxBuffPtr < SD_SPI.getHandle()->pTxBuffPtr);
                } else {
                    assert(SD_SPI.getHandle()->TxXferCount + 1 == SD_SPI.getHandle()->RxXferCount);
                }
            }
        }
        SPI2_IRQHandler();
        int status = sdcardSpi_transferStatus();
        assert(status >= 0);
        if (status == 1) {
            return retry + 1;
        }
    }
}

int main(void)
{
    assert(!spiIsBusy()); // No peripheral instance before first acquisition.
    sdcardSpi_portInit();
    sdcardSpi_setClock(400000);
    assert(sdcardSpi_acquire(400000));
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    const unsigned busyStates[] = {HAL_SPI_STATE_BUSY, HAL_SPI_STATE_BUSY_TX,
        HAL_SPI_STATE_BUSY_RX, HAL_SPI_STATE_BUSY_TX_RX, HAL_SPI_STATE_ABORT};
    for (unsigned state : busyStates) {
        handle->State = state;
        assert(spiIsBusy());
    }
    handle->State = HAL_SPI_STATE_ERROR;
    assert(!spiIsBusy());
    handle->State = HAL_SPI_STATE_READY;
    assert(!spiIsBusy());
    peripheral.SR |= SPI_FLAG_BSY;
    assert(spiIsBusy());
    peripheral.SR &= ~SPI_FLAG_BSY;
    spiWorkspace.busAcquired = true;
    assert(spiIsBusy());
    spiWorkspace.busAcquired = false;
    assert(!spiIsBusy());
    sdcardSpi_chipSelect(true);
    assert(xchg_spi(0xA5) == 0x5A);
    assert(sdcardSpi_transferStatus() == 0);
    unsigned changesBeforeAcquire = clockChanges;
    sdcardSpi_chipSelect(false);
    SD_SPI.getHandle()->Init.CLKPolarity = 1;
    SD_SPI.getHandle()->Init.CLKPhase = 1;
    SD_SPI.getHandle()->Init.FirstBit = 1;
    SD_SPI.getHandle()->Init.CRCCalculation = 1;
    SD_SPI.getHandle()->Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
    assert(sdcardSpi_acquire(400000));
    assert(clockChanges == changesBeforeAcquire); // SPIClass's cached fast path.
    assert(SD_SPI.getHandle()->Init.CLKPolarity == SPI_POLARITY_LOW);
    assert(SD_SPI.getHandle()->Init.CLKPhase == SPI_PHASE_1EDGE);
    assert(SD_SPI.getHandle()->Init.FirstBit == SPI_FIRSTBIT_MSB);
    assert(SD_SPI.getHandle()->Init.CRCCalculation == SPI_CRCCALCULATION_DISABLE);
    assert(SD_SPI.getHandle()->Init.BaudRatePrescaler == 48); // APB1 40 MHz / 128.
    sdcardSpi_chipSelect(true);
    uint8_t receive[32];
    memset(receive, 0xA5, sizeof(receive));
#ifdef AFATFS_DEBUG
    sdcardSpiFinishTrace_t finishBefore = *sdcardSpi_finishTrace();
#endif
    assert(sdcardSpi_startTransfer(NULL, receive, sizeof(receive)));
    assert(sdcardSpi_transferStatus() == 0 && selected);
    for (unsigned index = 0; index < sizeof(receive); index++) {
        assert(receive[index] == 0xA5);
    }
    assert(finishInterrupts() == sizeof(receive) / sizeof(uint16_t) + 1);
#ifdef AFATFS_DEBUG
    const sdcardSpiFinishTrace_t *finish = sdcardSpi_finishTrace();
    assert(finish->normalizeUs > finishBefore.normalizeUs && finish->restoreUs > finishBefore.restoreUs);
    assert(finish->finalizeUs - finishBefore.finalizeUs >=
        finish->normalizeUs - finishBefore.normalizeUs + finish->restoreUs - finishBefore.restoreUs);
#endif
    assert(selected && sdcardSpi_transferStatus() == 0);
    for (unsigned index = 0; index < sizeof(receive); index++) {
        assert(receive[index] == 0);
    }
    // Compare the previous two-IRQ pacing against joined RX/TX on a real
    // 256-byte payload, using the same delayed hardware/overrun model.
    uint8_t payload[256];
    memset(payload, 0xFF, sizeof(payload));
    assert(sdcardSpi_startTransfer(payload, payload, sizeof(payload)));
    SD_SPI.getHandle()->RxISR = mockReceive;
    unsigned legacyInterrupts = 0;
    for (;;) {
        advancePeripheral(SD_SPI.getHandle());
        if (SD_SPI.getHandle()->TxXferCount && __HAL_SPI_GET_FLAG(SD_SPI.getHandle(), SPI_FLAG_RXNE)) {
            __HAL_SPI_ENABLE_IT(SD_SPI.getHandle(), SPI_IT_TXE);
        }
        HAL_SPI_IRQHandler(SD_SPI.getHandle());
        legacyInterrupts++;
        int status = sdcardSpi_transferStatus();
        assert(status >= 0 && legacyInterrupts <= sizeof(payload) * 2);
        if (status == 1) {
            break;
        }
    }
    assert(legacyInterrupts == sizeof(payload) * 2);
    memset(payload, 0xFF, sizeof(payload));
    assert(sdcardSpi_startTransfer(payload, payload, sizeof(payload)));
    unsigned joinedInterrupts = finishInterrupts(32);
    assert(joinedInterrupts == sizeof(payload) + 1);
    assert(joinedInterrupts < legacyInterrupts);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == 0);
    }
    printf("HAL RX 256-byte IRQs: %u -> %u; final HAL close and no overrun passed.\n", legacyInterrupts, joinedInterrupts);
    assert(sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
    for (unsigned index = 0; index < 4; index++) {
        advancePeripheral(SD_SPI.getHandle());
        SPI2_IRQHandler();
    }
    sdcardSpi_abortTransfer();
    assert(!SD_SPI.getHandle()->count && !SD_SPI.getHandle()->Instance->inFlight);
    assert(sdcardSpi_transferStatus() == 0);
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT && peripheral.enabled);
    assert(xchg_spi(0xA5) == 0x5A);
    streamInput = true;
    wireIndex = 0;
    unsigned receivesBefore = genericReceives;
    unsigned transmitsBefore = genericTransmits;
    unsigned dispatchesBefore = genericDispatches;
    memset(payload, 0xA5, sizeof(payload));
    assert(sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_16BIT);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == 0xA5); // Dummy TX no longer prefills RX storage.
    }
#ifdef AFATFS_DEBUG
    uint32_t irqStarted = sdcardSpi_interruptCount();
#endif
    unsigned wordInterrupts = finishInterrupts(32);
    assert(genericReceives - receivesBefore == 1);
    assert(genericTransmits == transmitsBefore);
    assert(genericDispatches - dispatchesBefore == 2);
    printf("HAL word RX dispatches per 256 bytes: 129 -> 2; first TX/final RX remain in HAL.\n");
    assert(SD_SPI.getHandle()->pRxBuffPtr == payload + sizeof(payload));
    assert(SD_SPI.getHandle()->pTxBuffPtr == payload + sizeof(payload));
    assert(SD_SPI.getHandle()->TxXferCount == 0 && SD_SPI.getHandle()->RxXferCount == 0);
    printf("HAL word RX/TX generic calls per 256 bytes: 256 -> 1; pointer boundary, final counters and delayed RX pacing passed.\n");
#ifdef AFATFS_DEBUG
    assert(sdcardSpi_interruptCount() - irqStarted == wordInterrupts);
#endif
    assert(wordInterrupts == sizeof(payload) / sizeof(uint16_t) + 1);
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT && peripheral.enabled);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == wireByte(index));
    }
    assert(xchg_spi(0xA5) == 0x5A);
    printf("HAL RX word IRQs per 256 bytes: %u -> %u; byte order and 8-bit controls passed.\n", joinedInterrupts, wordInterrupts);
    assert(sdcardSpi_transferStatus() == 0);
    // Full-sector RX must preserve pacing and byte order across the former
    // 256-byte boundary, with one start/final close and one width restoration.
    alignas(uint16_t) uint8_t sector[512];
    wireIndex = 0;
    dispatchesBefore = genericDispatches;
    unsigned changesBefore = frameChanges;
    rcvr_spi_multi(sector, sizeof(sector));
    assert(sdcardSpi_transferStatus() == 0 && peripheral.inFlight == 0);
    unsigned sectorInterrupts = finishInterrupts(32);
    assert(sectorInterrupts == sizeof(sector) / sizeof(uint16_t) + 1);
    assert(genericDispatches - dispatchesBefore == 2);
    assert(frameChanges - changesBefore == 2);
    assert(SD_SPI.getHandle()->pRxBuffPtr == sector + sizeof(sector));
    assert(SD_SPI.getHandle()->pTxBuffPtr == sector + sizeof(sector));
    for (unsigned index = 0; index < sizeof(sector); index++) {
        assert(sector[index] == wireByte(index));
    }
    assert(selected && SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT);
    assert(xchg_spi(0xA5) == 0x5A);
    printf("HAL RX sector: 512 bytes, %u IRQs, two HAL dispatches, one 8-bit restore; delayed IRQ pacing passed.\n", sectorInterrupts);
    // Deferred RX exposes raw word order only after HAL restores 8-bit mode.
    // The protocol's bounded CRC loop owns normalization in this mode.
    wireIndex = 0;
    spiWorkspace.normalizeWithCrc = true;
#ifdef AFATFS_DEBUG
    finishBefore = *sdcardSpi_finishTrace();
#endif
    assert(sdcardSpi_startTransfer(NULL, sector, sizeof(sector)));
    assert(finishInterrupts(32) == sectorInterrupts);
    assert(spiWorkspace.normalizeWithCrc && SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT);
    for (unsigned index = 0; index < sizeof(sector); index += sizeof(uint16_t)) {
        assert(sector[index] == wireByte(index + 1));
        assert(sector[index + 1] == wireByte(index));
    }
#ifdef AFATFS_DEBUG
    assert(sdcardSpi_finishTrace()->normalizeUs == finishBefore.normalizeUs);
    assert(sdcardSpi_finishTrace()->restoreUs > finishBefore.restoreUs);
#endif
    sdcardSpi_abortTransfer();
    assert(!spiWorkspace.normalizeWithCrc);
    // Odd RX falls back to bytes and must clear the deferred-word contract.
    spiWorkspace.normalizeWithCrc = true;
    wireIndex = 0;
    assert(sdcardSpi_startTransfer(NULL, sector, 3));
    assert(!spiWorkspace.normalizeWithCrc);
    finishInterrupts(32);
    for (unsigned index = 0; index < 3; index++) {
        assert(sector[index] == wireByte(index));
    }
    // Dummy RX supports any byte count, but only even, aligned buffers enter
    // word mode. Verify boundaries, the original bit stream and fallback IRQs.
    for (uint16_t count = 1; count <= 18; count++) {
        wireIndex = 0;
        assert(sdcardSpi_startTransfer(NULL, payload, count));
        bool words = !(count % sizeof(uint16_t));
        assert(SD_SPI.getHandle()->Init.DataSize == (words ? SPI_DATASIZE_16BIT : SPI_DATASIZE_8BIT));
        assert(finishInterrupts(8) == (words ? count / sizeof(uint16_t) : count) + 1);
        for (uint16_t index = 0; index < count; index++) {
            assert(payload[index] == wireByte(index));
        }
        assert(xchg_spi(0xA5) == 0x5A);
    }
    alignas(uint16_t) uint8_t unalignedStorage[258];
    uint8_t *unaligned = unalignedStorage + 1;
    wireIndex = 0;
    spiWorkspace.normalizeWithCrc = true;
    assert(sdcardSpi_startTransfer(NULL, unaligned, sizeof(payload)));
    assert(!spiWorkspace.normalizeWithCrc);
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT);
    assert(finishInterrupts(8) == sizeof(payload) + 1);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(unaligned[index] == wireByte(index));
    }
    streamInput = false;
    // Short chunks, control bytes and odd transfer sizes retain exact byte order.
    for (uint16_t count = 1; count <= 17; count++) {
        uint8_t outgoing[17];
        for (uint16_t index = 0; index < count; index++) {
            outgoing[index] = static_cast<uint8_t>(index + count);
        }
        assert(sdcardSpi_startTransfer(outgoing, payload, count));
        unsigned interrupts = finishInterrupts();
        assert(interrupts == (count == 1 ? 2U : static_cast<unsigned>(count) + 1));
        for (uint16_t index = 0; index < count; index++) {
            assert(payload[index] == static_cast<uint8_t>(outgoing[index] ^ 0xFF));
        }
    }
    static const uint8_t transmit[] = {0x12, 0x34, 0x56};
    assert(sdcardSpi_startTransfer(transmit, NULL, sizeof(transmit)));
    assert(!sdcardSpi_startTransfer(transmit, NULL, sizeof(transmit)));
    finishInterrupts();
    assert(selected && transmit[0] == 0x12);
    for (unsigned index = 0; index < sizeof(sector); index++) {
        sector[index] = static_cast<uint8_t>(index * 13 + 7);
    }
    captureTransmit = true;
    capturedTransmitCount = 0;
    spiWorkspace.byte = 0xA5;
    unsigned genericBefore = genericTransmits;
    dispatchesBefore = genericDispatches;
    xmit_spi_multi(sector, sizeof(sector));
    assert(sdcardSpi_transferStatus() == 0 && genericTransmits == genericBefore);
    // Completion must wait for all RX drains, even when IRQs are delayed.
    assert(finishInterrupts(32) == sizeof(sector) / sizeof(uint16_t) + 1);
    assert(genericDispatches - dispatchesBefore == 2);
    assert(capturedTransmitCount == sizeof(sector) && selected);
    assert(SD_SPI.getHandle()->pRxBuffPtr == reinterpret_cast<uint8_t *>(&spiWorkspace.receivedCrc) + sizeof(uint16_t));
    assert(spiWorkspace.byte == 0xA5 && !spiWorkspace.normalizeWithCrc);
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT);
    for (unsigned index = 0; index < sizeof(sector); index++) {
        assert(sector[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    alignas(uint16_t) uint8_t unalignedTransmit[SDCARD_BLOCK_SIZE + 2];
    unalignedTransmit[0] = 0xA5;
    unalignedTransmit[sizeof(unalignedTransmit) - 1] = 0x5A;
    memcpy(unalignedTransmit + 1, sector, sizeof(sector));
    capturedTransmitCount = 0;
    dispatchesBefore = genericDispatches;
    assert(sdcardSpi_startTransfer(unalignedTransmit + 1, NULL, sizeof(sector)));
    assert(finishInterrupts(32) == sizeof(sector) / sizeof(uint16_t) + 1);
    assert(genericDispatches - dispatchesBefore == 2);
    assert(capturedTransmitCount == sizeof(sector));
    assert(!memcmp(unalignedTransmit + 1, sector, sizeof(sector)));
    assert(unalignedTransmit[0] == 0xA5 && unalignedTransmit[sizeof(unalignedTransmit) - 1] == 0x5A);
    assert(spiWorkspace.byte == 0xA5);
    captureTransmit = false;
    printf("SPI3-compatible TX: 257 IRQs, HAL dispatches 257 -> 2, ordered words, discarded RX, immutable source and no overrun passed.\n");
    xmit_spi_multi(sector, sizeof(sector));
    for (unsigned index = 0; index < 64; index++) {
        advancePeripheral(SD_SPI.getHandle());
        SPI2_IRQHandler();
        assert(peripheral.inFlight <= 1 && sdcardSpi_transferStatus() == 0);
    }
    sdcardSpi_abortTransfer();
    assert(!SD_SPI.getHandle()->count && !peripheral.inFlight && sdcardSpi_transferStatus() == 0);
    xmit_spi_multi(sector, sizeof(sector));
    SPI2_IRQHandler();
    advancePeripheral(SD_SPI.getHandle());
    peripheral.SR |= SPI_FLAG_OVR;
    SPI2_IRQHandler();
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    for (unsigned index = 0; index < sizeof(sector); index++) {
        assert(sector[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    // Disabled RX interrupts must not consume a pending word, even if the
    // nonfinal handler remains installed. Re-enabling resumes asynchronously.
    assert(sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
    SPI2_IRQHandler();
    advancePeripheral(SD_SPI.getHandle());
    __HAL_SPI_DISABLE_IT(SD_SPI.getHandle(), SPI_IT_RXNE);
    uint16_t remainingBefore = SD_SPI.getHandle()->RxXferCount;
    dispatchesBefore = genericDispatches;
    SPI2_IRQHandler();
    assert(genericDispatches == dispatchesBefore + 1);
    assert(SD_SPI.getHandle()->RxXferCount == remainingBefore);
    __HAL_SPI_ENABLE_IT(SD_SPI.getHandle(), SPI_IT_RXNE);
    finishInterrupts(32);
    assert(sdcardSpi_startTransfer(sector, NULL, sizeof(sector)));
    SPI2_IRQHandler();
    advancePeripheral(SD_SPI.getHandle());
    __HAL_SPI_DISABLE_IT(SD_SPI.getHandle(), SPI_IT_RXNE);
    remainingBefore = SD_SPI.getHandle()->RxXferCount;
    dispatchesBefore = genericDispatches;
    SPI2_IRQHandler();
    assert(genericDispatches == dispatchesBefore + 1);
    assert(SD_SPI.getHandle()->RxXferCount == remainingBefore);
    __HAL_SPI_ENABLE_IT(SD_SPI.getHandle(), SPI_IT_RXNE);
    finishInterrupts(32);
    // Every hardware error must fall back to HAL, including error + RXNE.
    const uint32_t errorFlags[] = {SPI_FLAG_OVR, SPI_FLAG_MODF, SPI_FLAG_FRE};
    for (unsigned index = 0; index < sizeof(errorFlags) / sizeof(errorFlags[0]); index++) {
        for (unsigned direction = 0; direction < 2; direction++) {
            assert(direction ? sdcardSpi_startTransfer(sector, NULL, sizeof(sector))
                             : sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
            SPI2_IRQHandler();
            for (unsigned progress = 0; progress < 3; progress++) {
                advancePeripheral(SD_SPI.getHandle());
                SPI2_IRQHandler();
            }
            advancePeripheral(SD_SPI.getHandle());
            peripheral.SR |= errorFlags[index];
            remainingBefore = SD_SPI.getHandle()->RxXferCount;
            dispatchesBefore = genericDispatches;
            SPI2_IRQHandler();
            assert(genericDispatches == dispatchesBefore + 1);
            assert(SD_SPI.getHandle()->RxXferCount == remainingBefore);
            assert(sdcardSpi_transferStatus() == -1);
#ifdef AFATFS_DEBUG
            if (!direction) {
                sdcardSpi_captureFailure(19);
                unsigned transmitRemaining = static_cast<unsigned>((SD_SPI.getHandle()->pTxBuffPtr -
                    SD_SPI.getHandle()->pRxBuffPtr) / sizeof(uint16_t));
                assert(sdcardSpi_getFailure()->transmitRemaining == transmitRemaining);
                assert(sdcardSpi_getFailure()->receiveRemaining == transmitRemaining + 1);
                memset(&spiFailure, 0, sizeof(spiFailure));
            }
#endif
            sdcardSpi_abortTransfer();
        }
    }
    assert(sdcardSpi_startTransfer(NULL, receive, sizeof(receive)));
    spiWorkspace.paced = false;
    SD_SPI.getHandle()->TxISR = mockTransmit;
    for (unsigned index = 0; index < 3; index++) {
        advancePeripheral(SD_SPI.getHandle());
        SPI2_IRQHandler();
    }
    assert(sdcardSpi_transferStatus() == -1 && SD_SPI.getHandle()->ErrorCode == HAL_SPI_ERROR_OVR);
#ifdef AFATFS_DEBUG
    sdcardSpi_captureFailure(17);
    const sdcardSpiFailure_t *failure = sdcardSpi_getFailure();
    assert(failure->recorded && failure->halError == HAL_SPI_ERROR_OVR && failure->protocolState == 17);
    sdcardSpi_abortTransfer();
    sdcardSpi_captureFailure(0);
    assert(failure->halError == HAL_SPI_ERROR_OVR && failure->protocolState == 17);
#else
    sdcardSpi_abortTransfer();
#endif
    rejectStart = true;
    assert(!sdcardSpi_startTransfer(transmit, NULL, sizeof(transmit)));
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    rejectStart = false;
    assert(sdcardSpi_startTransfer(transmit, NULL, sizeof(transmit)));
    HAL_SPI_ErrorCallback(SD_SPI.getHandle());
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    rejectFrameChange = true;
    assert(!sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
    assert(sdcardSpi_transferStatus() == -1);
    rejectFrameChange = false;
    sdcardSpi_abortTransfer();
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT && peripheral.enabled);
    assert(xchg_spi(0xA5) == 0x5A);
    spiWorkspace.normalizeWithCrc = true;
    assert(sdcardSpi_startTransfer(NULL, payload, sizeof(payload)));
    while (SD_SPI.getHandle()->count) {
        advancePeripheral(SD_SPI.getHandle());
        SPI2_IRQHandler();
    }
    // A failed 8-bit restore must not publish a successful read to the poll.
    rejectFrameChange = true;
    assert(sdcardSpi_transferStatus() == -1);
    rejectFrameChange = false;
    sdcardSpi_abortTransfer();
    assert(SD_SPI.getHandle()->Init.DataSize == SPI_DATASIZE_8BIT && peripheral.enabled);
    assert(xchg_spi(0xA5) == 0x5A);
    sdcardSpi_chipSelect(false);
    sdcardSpi_setClock(20000000);
    rejectFrameChange = true;
    assert(!sdcardSpi_acquire(20000000));
    assert(!selected);
    rejectFrameChange = false;
    assert(sdcardSpi_acquire(20000000));
    assert(clockChanges == 2 && aborts >= 2);
    assert(frameChanges > 0);
    sdcardSpi_portEnd();
    assert(!interruptEnabled && !SD_SPI.getHandle()->Instance);
    sdcardSpi_portInit();
    assert(sdcardSpi_configureDma(true));
    sdcardSpi_setClock(20000000);
    assert(sdcardSpi_acquire(20000000));
    sdcardSpi_chipSelect(true);
    memset(sector, 0xA5, sizeof(sector));
    assert(sdcardSpi_startTransfer(NULL, sector, sizeof(sector)));
    assert(!sdcardSpi_configureDma(false));
    assert(handle->Init.DataSize == SPI_DATASIZE_8BIT);
    assert(sdcardSpi_transferStatus() == 0 && sector[0] == 0xA5);
    DMA1_Stream3_IRQHandler(); // RX callback alone must not release TX ownership.
    assert(sdcardSpi_transferStatus() == 0);
    DMA1_Stream4_IRQHandler();
    assert(sdcardSpi_transferStatus() == 1 && selected);
    for (unsigned index = 0; index < sizeof(sector); index++) {
        assert(sector[index] == wireByte(index));
    }
    assert(sdcardSpi_startTransfer(sector, NULL, sizeof(sector)));
    DMA1_Stream4_IRQHandler();
    assert(sdcardSpi_transferStatus() == 0);
    DMA1_Stream3_IRQHandler();
    assert(sdcardSpi_transferStatus() == 1 && dmaModelWrites == sizeof(sector));
    for (unsigned index = 0; index < sizeof(sector); index++) {
        assert(sector[index] == wireByte(index));
    }
    assert(sdcardSpi_startTransfer(NULL, sector, sizeof(sector)));
    sdcardSpi_abortTransfer();
    memset(sector, 0xA5, sizeof(sector));
    DMA1_Stream3_IRQHandler();
    DMA1_Stream4_IRQHandler();
    assert(sector[0] == 0xA5 && sdcardSpi_transferStatus() == 0);
    assert(sdcardSpi_startTransfer(NULL, sector, sizeof(sector)));
    dmaModelError = true;
    DMA1_Stream3_IRQHandler();
    assert(sdcardSpi_transferStatus() == -1);
    sdcardSpi_abortTransfer();
    dmaModelError = false;
    rejectStart = true;
    assert(!sdcardSpi_startTransfer(NULL, sector, sizeof(sector)));
    assert(sdcardSpi_transferStatus() == -1);
    rejectStart = false;
    sdcardSpi_abortTransfer();
    uint8_t command[6] = {};
    assert(sdcardSpi_startTransfer(command, NULL, sizeof(command)));
    finishInterrupts();
    sdcardSpi_portEnd();
    assert(!handle->hdmarx && !handle->hdmatx);
    assert(sdcardSpi_configureDma(false));
    puts("SPI DMA: delayed RX/TX, exact bytes, IRQ order, ownership, error, abort, short IT commands and teardown passed.");
    return 0;
}
