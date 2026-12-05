// Delayed DMA model for the actual STM32 SPI port; no payload moves at start.
struct DmaStreamModel {
    uint32_t CR;
};
struct DMA_HandleTypeDef {
    DmaStreamModel *Instance;
    struct {
        uint32_t Channel;
        uint32_t Direction;
        uint32_t PeriphInc;
        uint32_t MemInc;
        uint32_t PeriphDataAlignment;
        uint32_t MemDataAlignment;
        uint32_t Mode;
        uint32_t Priority;
        uint32_t FIFOMode;
    } Init;
    SPI_HandleTypeDef *Parent;
    unsigned State;
};
static DmaStreamModel dmaModelReceive;
static DmaStreamModel dmaModelTransmit;
#define SPI2 (&peripheral)
#define DMA1_Stream3 (&dmaModelReceive)
#define DMA1_Stream4 (&dmaModelTransmit)
#define DMA1_Stream3_IRQn 13
#define DMA1_Stream4_IRQn 14
#define DMA_SxCR_EN 1
#define DMA_CHANNEL_0 0
#define DMA_PERIPH_TO_MEMORY 0
#define DMA_MEMORY_TO_PERIPH 1
#define DMA_PINC_DISABLE 0
#define DMA_MINC_DISABLE 0
#define DMA_MINC_ENABLE 1
#define DMA_PDATAALIGN_BYTE 0
#define DMA_MDATAALIGN_BYTE 0
#define DMA_NORMAL 0
#define DMA_PRIORITY_VERY_HIGH 3
#define DMA_FIFOMODE_DISABLE 0
#define HAL_DMA_STATE_BUSY 2
#define __HAL_RCC_DMA1_CLK_ENABLE() ((void)0)
#define __HAL_LINKDMA(handle, field, channel) do { (handle)->field = &(channel); (channel).Parent = (handle); } while (0)
static unsigned dmaModelWrites;
static bool dmaModelError;
static unsigned HAL_DMA_GetState(DMA_HandleTypeDef *channel)
{
    return channel->State;
}
static HAL_StatusTypeDef HAL_DMA_Init(DMA_HandleTypeDef *channel)
{
    assert(channel->State != HAL_DMA_STATE_BUSY);
    channel->State = 1;
    return HAL_OK;
}
static HAL_StatusTypeDef HAL_DMA_Abort(DMA_HandleTypeDef *channel)
{
    channel->State = 1;
    channel->Instance->CR = 0;
    return HAL_OK;
}
static HAL_StatusTypeDef HAL_DMA_DeInit(DMA_HandleTypeDef *channel)
{
    return HAL_DMA_Abort(channel);
}
static HAL_StatusTypeDef HAL_SPI_TransmitReceive_DMA(SPI_HandleTypeDef *handle, uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    if (rejectStart) {
        return HAL_ERROR;
    }
    assert(handle->Init.DataSize == SPI_DATASIZE_8BIT && count == 512);
    handle->pTxBuffPtr = transmit;
    handle->pRxBuffPtr = receive;
    handle->count = count;
    handle->hdmarx->State = HAL_DMA_STATE_BUSY;
    handle->hdmatx->State = HAL_DMA_STATE_BUSY;
    handle->hdmarx->Instance->CR = DMA_SxCR_EN;
    handle->hdmatx->Instance->CR = DMA_SxCR_EN;
    return HAL_OK;
}
void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef *handle);
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *handle);
static void HAL_DMA_IRQHandler(DMA_HandleTypeDef *channel)
{
    if (channel->State != HAL_DMA_STATE_BUSY) {
        return;
    }
    channel->State = 1;
    channel->Instance->CR = 0;
    SPI_HandleTypeDef *handle = channel->Parent;
    if (channel != handle->hdmarx) {
        return;
    }
    if (dmaModelError) {
        HAL_SPI_ErrorCallback(handle);
        return;
    }
    for (unsigned index = 0; index < handle->count; index++) {
        if (handle->hdmatx->Init.MemInc == DMA_MINC_DISABLE) {
            assert(*handle->pTxBuffPtr == 0xFF);
            handle->pRxBuffPtr[index] = wireByte(index);
        } else {
            assert(handle->pTxBuffPtr[index] == wireByte(index));
            assert(handle->hdmarx->Init.MemInc == DMA_MINC_DISABLE);
            *handle->pRxBuffPtr = 0xFF;
            dmaModelWrites++;
        }
    }
    handle->count = 0;
    HAL_SPI_TxRxCpltCallback(handle);
}
