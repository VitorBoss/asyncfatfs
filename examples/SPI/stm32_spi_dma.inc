// STM32F4 SPI2: DMA1 channel 0, RX stream 3 and TX stream 4.
// No payload buffer: RX clocks a fixed 0xFF source; TX drains into one byte.
static DMA_HandleTypeDef spiDmaReceive;
static DMA_HandleTypeDef spiDmaTransmit;
static uint8_t spiDmaDummy = 0xFF;
static uint8_t spiDmaDiscard;
static bool spiDmaEnabled;
static bool spiDmaLinked;

bool sdcardSpi_configureDma(bool enabled)
{
    if (spiWorkspace.busAcquired || spiWorkspace.pending ||
        spiWorkspace.transferState == SPI_TRANSFER_ACTIVE || spiDmaLinked) {
        return false;
    }
    spiDmaEnabled = enabled;
    return true;
}

static void sdcardSpi_dmaAbort(void)
{
    if (!spiDmaLinked) {
        return;
    }
    NVIC_DisableIRQ(DMA1_Stream3_IRQn);
    NVIC_DisableIRQ(DMA1_Stream4_IRQn);
    if (HAL_DMA_GetState(&spiDmaReceive) == HAL_DMA_STATE_BUSY) {
        HAL_DMA_Abort(&spiDmaReceive);
    }
    if (HAL_DMA_GetState(&spiDmaTransmit) == HAL_DMA_STATE_BUSY) {
        HAL_DMA_Abort(&spiDmaTransmit);
    }
    NVIC_ClearPendingIRQ(DMA1_Stream3_IRQn);
    NVIC_ClearPendingIRQ(DMA1_Stream4_IRQn);
}

static void sdcardSpi_dmaEnd(void)
{
    if (spiDmaLinked) {
        sdcardSpi_dmaAbort();
        HAL_DMA_DeInit(&spiDmaReceive);
        HAL_DMA_DeInit(&spiDmaTransmit);
        SPI_HandleTypeDef *handle = SD_SPI.getHandle();
        handle->hdmarx = NULL;
        handle->hdmatx = NULL;
        spiDmaLinked = false;
    }
    spiDmaEnabled = false;
}

static HAL_StatusTypeDef sdcardSpi_dmaStart(const uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    SPI_HandleTypeDef *handle = SD_SPI.getHandle();
    if (handle->Instance != SPI2) {
        return HAL_ERROR;
    }
    // F4 CCM is CPU-only; reject rather than silently corrupt DMA payload.
    uintptr_t transmitAddress = reinterpret_cast<uintptr_t>(transmit);
    uintptr_t receiveAddress = reinterpret_cast<uintptr_t>(receive);
    if ((transmitAddress >= 0x10000000U && transmitAddress < 0x20000000U) ||
        (receiveAddress >= 0x10000000U && receiveAddress < 0x20000000U)) {
        return HAL_ERROR;
    }
    __HAL_RCC_DMA1_CLK_ENABLE();
    if (!spiDmaLinked) {
        if (handle->hdmarx || handle->hdmatx ||
            (DMA1_Stream3->CR & DMA_SxCR_EN) || (DMA1_Stream4->CR & DMA_SxCR_EN)) {
            return HAL_ERROR;
        }
        spiDmaReceive.Instance = DMA1_Stream3;
        spiDmaTransmit.Instance = DMA1_Stream4;
        __HAL_LINKDMA(handle, hdmarx, spiDmaReceive);
        __HAL_LINKDMA(handle, hdmatx, spiDmaTransmit);
        spiDmaLinked = true;
    }
    DMA_HandleTypeDef *channels[] = {&spiDmaReceive, &spiDmaTransmit};
    for (unsigned index = 0; index < 2; index++) {
        DMA_HandleTypeDef *channel = channels[index];
        channel->Init.Channel = DMA_CHANNEL_0;
        channel->Init.Direction = index == 0 ? DMA_PERIPH_TO_MEMORY : DMA_MEMORY_TO_PERIPH;
        channel->Init.PeriphInc = DMA_PINC_DISABLE;
        channel->Init.MemInc = (index == 0 ? receive != NULL : transmit != NULL) ? DMA_MINC_ENABLE : DMA_MINC_DISABLE;
        channel->Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
        channel->Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
        channel->Init.Mode = DMA_NORMAL;
        channel->Init.Priority = DMA_PRIORITY_VERY_HIGH;
        channel->Init.FIFOMode = DMA_FIFOMODE_DISABLE;
        if (HAL_DMA_Init(channel) != HAL_OK) {
            return HAL_ERROR;
        }
    }
    NVIC_SetPriority(DMA1_Stream3_IRQn, 5);
    NVIC_SetPriority(DMA1_Stream4_IRQn, 5);
    NVIC_ClearPendingIRQ(DMA1_Stream3_IRQn);
    NVIC_ClearPendingIRQ(DMA1_Stream4_IRQn);
    NVIC_EnableIRQ(DMA1_Stream3_IRQn);
    NVIC_EnableIRQ(DMA1_Stream4_IRQn);
    return HAL_SPI_TransmitReceive_DMA(handle, transmit ? const_cast<uint8_t *>(transmit) : &spiDmaDummy,
        receive ? receive : &spiDmaDiscard, count);
}

extern "C" void DMA1_Stream3_IRQHandler(void)
{
#ifdef AFATFS_DEBUG
    spiIrqCount++;
#endif
    if (spiDmaLinked) {
        HAL_DMA_IRQHandler(&spiDmaReceive);
    }
}

extern "C" void DMA1_Stream4_IRQHandler(void)
{
#ifdef AFATFS_DEBUG
    spiIrqCount++;
#endif
    if (spiDmaLinked) {
        HAL_DMA_IRQHandler(&spiDmaTransmit);
    }
}
