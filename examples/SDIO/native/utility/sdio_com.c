/**
 * @brief STM32 SDIO/SDMMC HAL transport, clock negotiation and DMA support.
 * @file sdio_com.c
 * @note DMA transfers use caller-owned buffers; CPU D-cache maintenance is
 * performed where required. No filesystem cache or sector staging is allocated.
 */
/*
 * Copyright (c) 2016 Frederic Pillon <frederic.pillon@st.com> for
 * STMicroelectronics. All right reserved.
 * This file is free software; you can redistribute it and/or modify
 * it under the terms of either the GNU General Public License version 2
 * or the GNU Lesser General Public License version 2.1, both as
 * published by the Free Software Foundation.
 */
#include "sdio_com.h"

#if defined(STM32_SDIO_ENABLED)

#include "pinconfig.h"
#include "stm32yyxx_ll_sdmmc.h"

#ifndef __ASSEMBLER__
#include "stm32f4xx_hal.h"

#if defined(STM32F4xx) && defined(AFATFS_USE_SDIO)
/* Flush each SDIO clock transition before the next POWER/CLKCR access.
 * The legacy F4 HAL's consecutive bit-band writes can leave CLKEN clear
 * after upload. These helpers preserve the other clock configuration bits. */
static inline void sd_disable_clock(SD_TypeDef *controller)
{
    CLEAR_BIT(controller->CLKCR, SDIO_CLKCR_CLKEN);
    __DSB();
    (void)controller->CLKCR;
}

static inline void sd_enable_clock(SD_TypeDef *controller)
{
    (void)controller->POWER;
    __DSB();
    SET_BIT(controller->CLKCR, SDIO_CLKCR_CLKEN);
    __DSB();
    (void)controller->CLKCR;
}

#undef __SDIO_ENABLE
#undef __SDIO_DISABLE
#define __SDIO_ENABLE(controller) sd_enable_clock(controller)
#define __SDIO_DISABLE(controller) sd_disable_clock(controller)
#endif
#endif

#if defined(HAL_MMC_MODULE_ENABLED)
#define SD_CALL(obj, name, ...) ((obj)->isMMC ? \
  HAL_MMC_##name(&(obj)->mmc, ##__VA_ARGS__) : HAL_SD_##name(&(obj)->handle, ##__VA_ARGS__))
#else
#define SD_CALL(obj, name, ...) HAL_SD_##name(&(obj)->handle, ##__VA_ARGS__)
#endif

/* Ownership is per controller, so SDMMC1 and SDMMC2 can coexist. */
static sd_t *volatile sd_owner[2];
static void sd_release(sd_t *obj);

#if SDIO_USE_EXTERNAL_DMA
static void sd_stream_clear(sd_t *obj);
#endif

/* Some packages omit whole signal maps (e.g. H562 LQFP64 has no D5).
 * Required D0/CMD/CK references still pull the variant object from archives.
 */
#pragma weak PinMap_SD_DATA1
#pragma weak PinMap_SD_DATA2
#pragma weak PinMap_SD_DATA3
#pragma weak PinMap_SD_DATA4
#pragma weak PinMap_SD_DATA5
#pragma weak PinMap_SD_DATA6
#pragma weak PinMap_SD_DATA7

/**
 * @brief Map a supported peripheral instance to its controller ownership slot.
 */
static int sd_slot(SD_TypeDef *instance)
{
#if defined(SDIO)
  if (instance == SDIO) { return 0; }
#endif
#if defined(SDMMC1)
  if (instance == SDMMC1) { return 0; }
#endif
#if defined(SDMMC2)
  if (instance == SDMMC2) { return 1; }
#endif
  return -1;
}

/**
 * @brief Access the HAL error field for the selected media type.
 */
static volatile uint32_t *sd_error(sd_t *obj)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) { return &obj->mmc.ErrorCode; }
#endif
  return &obj->handle.ErrorCode;
}

/**
 * @brief Return the active SD/MMC HAL error mask, or a parameter error for null.
 * @param obj Controller to inspect.
 */
uint32_t sd_getError(const sd_t *obj)
{
  if (!obj) { return HAL_SD_ERROR_PARAM; }
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) { return obj->mmc.ErrorCode; }
#endif
  return obj->handle.ErrorCode;
}

/**
 * @brief Enable or disable recording of bounded operation snapshots.
 * @param obj Controller to configure.
 * @param enabled Whether recording is enabled.
 */
void sd_setLogging(sd_t *obj, bool enabled)
{
#if SDIO_LOG_CAPACITY > 0
  if (obj && obj->logging != enabled) { obj->logging = enabled; obj->log_pending = false; }
#else
  UNUSED(obj); UNUSED(enabled);
#endif
}

/**
 * @brief Clear retained operation snapshots.
 * @param obj Controller whose log is cleared.
 */
void sd_clearLog(sd_t *obj)
{
#if SDIO_LOG_CAPACITY > 0
  if (obj) { obj->log_count = 0; obj->log_next = 0; }
#else
  UNUSED(obj);
#endif
}

/**
 * @brief Return the retained entry count, or zero when storage is disabled.
 * @param obj Controller to inspect.
 */
uint32_t sd_getLogCount(const sd_t *obj)
{
#if SDIO_LOG_CAPACITY > 0
  return obj ? obj->log_count : 0;
#else
  UNUSED(obj); return 0;
#endif
}

/**
 * @brief Copy a retained operation snapshot.
 * @param obj Controller to inspect.
 * @param index Zero-based index, oldest first.
 * @param[out] entry Destination snapshot.
 * @return True if an entry was copied.
 */
bool sd_getLog(const sd_t *obj, uint32_t index, sd_log_entry_t *entry)
{
#if SDIO_LOG_CAPACITY > 0
  if (!obj || !entry || index >= obj->log_count) { return false; }
  *entry = obj->log[(obj->log_next + SDIO_LOG_CAPACITY - obj->log_count + index) % SDIO_LOG_CAPACITY];
  return true;
#else
  UNUSED(obj); UNUSED(index); UNUSED(entry); return false;
#endif
}

/* Called only from the foreground API, never from an IRQ. In particular,
 * DMA completion is observed by wait()/isBusy() before reading card status.
 * A rejected request must not inspect another object's controller registers.
 */
/**
 * @brief Append an operation snapshot, reading registers only when available.
 */
static void sd_log_record(sd_t *obj, sd_log_operation_e operation, sd_log_phase_e phase,
                          uint32_t address, uint32_t blocks, sd_status_e status)
{
#if SDIO_LOG_CAPACITY > 0
  if (!obj || !obj->logging) { return; }
  sd_log_entry_t entry = {0};
  entry.timestamp = HAL_GetTick();
  entry.instance = (uintptr_t)obj->sd;
  entry.address = address;
  entry.blocks = blocks;
  entry.error = sd_getError(obj);
  entry.operation = operation;
  entry.phase = phase;
  entry.status = status;
  entry.requested_clock = obj->requested_clock;
  entry.actual_clock = obj->actual_clock;
  entry.mode = obj->busMode;
  entry.mmc = obj->isMMC;
  entry.dma = obj->useDMA;
  entry.high_speed = obj->high_speed;
  int slot = sd_slot(obj->sd);
  if (slot >= 0 && sd_owner[slot] == obj) {
    entry.command = obj->sd->CMD;
    entry.argument = obj->sd->ARG;
    entry.response[0] = obj->sd->RESP1;
    entry.response[1] = obj->sd->RESP2;
    entry.response[2] = obj->sd->RESP3;
    entry.response[3] = obj->sd->RESP4;
    entry.registers_valid = true;
  }
  obj->log[obj->log_next] = entry;
  obj->log_next = (obj->log_next + 1U) % SDIO_LOG_CAPACITY;
  if (obj->log_count < SDIO_LOG_CAPACITY) { ++obj->log_count; }
#else
  UNUSED(obj); UNUSED(operation); UNUSED(phase); UNUSED(address); UNUSED(blocks); UNUSED(status);
#endif
}

/**
 * @brief Record submission and track a pending operation for later completion.
 */
static void sd_log_submit(sd_t *obj, sd_log_operation_e operation, uint32_t address,
                          uint32_t blocks, sd_status_e status)
{
  sd_log_record(obj, operation, SD_LOG_SUBMIT, address, blocks, status);
#if SDIO_LOG_CAPACITY > 0
  if (obj && obj->logging && status == SD_OK) {
    obj->log_pending = true;
    obj->log_operation = operation;
    obj->log_address = address;
    obj->log_blocks = blocks;
  }
#endif
}

/**
 * @brief Record the final status of the pending operation once.
 */
static void sd_log_finish(sd_t *obj, sd_status_e status)
{
#if SDIO_LOG_CAPACITY > 0
  if (obj && obj->log_pending) {
    sd_log_record(obj, obj->log_operation, SD_LOG_COMPLETE, obj->log_address, obj->log_blocks, status);
    obj->log_pending = false;
  }
#else
  UNUSED(obj); UNUSED(status);
#endif
}

/**
 * @brief Test whether the selected SD/MMC HAL handle is transferring.
 */
static bool sd_hal_busy(sd_t *obj)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) { return HAL_MMC_GetState(&obj->mmc) != HAL_MMC_STATE_READY; }
#endif
  return HAL_SD_GetState(&obj->handle) != HAL_SD_STATE_READY;
}

/**
 * @brief Query card transfer state through the selected HAL media API.
 */
static bool sd_card_ready(sd_t *obj)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) { return HAL_MMC_GetCardState(&obj->mmc) == HAL_MMC_CARD_TRANSFER; }
#endif
  return HAL_SD_GetCardState(&obj->handle) == HAL_SD_CARD_TRANSFER;
}

#ifdef AFATFS_DEBUG
/**
 * @brief Weak debug observer for interrupt snapshots; does nothing by default.
 */
__weak void sd_debug_irq_event(const void *instance, uint8_t kind, const sd_debug_snapshot_t *snapshot)
{
    UNUSED(instance);
    UNUSED(kind);
    UNUSED(snapshot);
}

/**
 * @brief Copy debug hardware progress without starting a transfer.
 * @param object Controller to inspect.
 * @param[out] snapshot Destination hardware snapshot.
 * @return True if the controller registers are available.
 * @note Available only with AFATFS_DEBUG.
 */
bool sd_debug_snapshot(const sd_t *object, sd_debug_snapshot_t *snapshot)
{
    if (!object || !object->initialized || !object->sd || !snapshot) {
        return false;
    }
    *snapshot = (sd_debug_snapshot_t){0};
    snapshot->status = object->sd->STA;
    snapshot->dataEnd = (snapshot->status & (1UL << 8)) != 0;
    snapshot->dataRemaining = object->sd->DCOUNT;
    // Read the actual pad through IDR, including alternate-function mode.
    // Do not change pin mode, pulls, GPIO clocks or output registers.
    if (object->pin_d0 != NC) {
        GPIO_TypeDef *gpioPort = get_GPIO_Port(STM_PORT(object->pin_d0));
        if (gpioPort) {
            snapshot->dat0Valid = true;
            snapshot->dat0High = (gpioPort->IDR & STM_GPIO_PIN(object->pin_d0)) != 0;
        }
    }
#if defined(HAL_MMC_MODULE_ENABLED)
    snapshot->halState = object->isMMC ? object->mmc.State : object->handle.State;
    snapshot->halBusy = object->isMMC ? object->mmc.State != HAL_MMC_STATE_READY : object->handle.State != HAL_SD_STATE_READY;
#else
    snapshot->halState = object->handle.State;
    snapshot->halBusy = object->handle.State != HAL_SD_STATE_READY;
#endif
    snapshot->dmaRxCounter = SD_DEBUG_COUNTER_UNAVAILABLE;
    snapshot->dmaTxCounter = SD_DEBUG_COUNTER_UNAVAILABLE;
#if SDIO_USE_EXTERNAL_DMA
    snapshot->externalDma = true;
    if (object->dma_rx.Instance) {
        snapshot->dmaRxCounter = __HAL_DMA_GET_COUNTER(&object->dma_rx);
#if !defined(STM32F1xx)
        snapshot->dmaRxPeripheralFlow = (object->dma_rx.Instance->CR & DMA_SxCR_PFCTRL) != 0;
#endif
        snapshot->dmaRxState = object->dma_rx.State;
#if defined(STM32F1xx)
        if (__HAL_DMA_GET_FLAG(&object->dma_rx, DMA_FLAG_TC4)) {
#else
        if (__HAL_DMA_GET_FLAG(&object->dma_rx, __HAL_DMA_GET_TC_FLAG_INDEX(&object->dma_rx))) {
#endif
            snapshot->dmaTcFlags |= SD_DEBUG_DMA_RX_TC;
        }
    }
    if (object->dma_tx.Instance) {
        snapshot->dmaTxCounter = __HAL_DMA_GET_COUNTER(&object->dma_tx);
#if !defined(STM32F1xx)
        snapshot->dmaTxPeripheralFlow = (object->dma_tx.Instance->CR & DMA_SxCR_PFCTRL) != 0;
#endif
        snapshot->dmaTxState = object->dma_tx.State;
#if defined(STM32F1xx)
        if (__HAL_DMA_GET_FLAG(&object->dma_tx, DMA_FLAG_TC4)) {
#else
        if (__HAL_DMA_GET_FLAG(&object->dma_tx, __HAL_DMA_GET_TC_FLAG_INDEX(&object->dma_tx))) {
#endif
            snapshot->dmaTcFlags |= SD_DEBUG_DMA_TX_TC;
        }
    }
#endif
    return true;
}

/**
 * @brief Publish a debug IRQ snapshot to the optional observer.
 */
static void sd_debug_emit(sd_t *object, uint8_t kind)
{
    sd_debug_snapshot_t snapshot;
    if (sd_debug_snapshot(object, &snapshot)) {
        sd_debug_irq_event(object->sd, kind, &snapshot);
    }
}
#endif

/**
 * @brief Return media capacity in 512-byte logical sectors.
 */
static uint32_t sd_block_count(sd_t *obj)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) { return obj->mmc.MmcCard.LogBlockNbr; }
#endif
  return obj->handle.SdCard.LogBlockNbr;
}

/**
 * @brief Enable/reset or disable the selected peripheral clock.
 */
static void sd_clock(sd_t *obj, bool enable)
{
#if defined(SDIO)
  UNUSED(obj);
  if (enable) { __HAL_RCC_SDIO_CLK_ENABLE(); }
#if defined(__HAL_RCC_SDIO_FORCE_RESET)
  __HAL_RCC_SDIO_FORCE_RESET();
  __HAL_RCC_SDIO_RELEASE_RESET();
#else
  /* F1 has no RCC reset bit for SDIO. Restore its writable registers. */
  SDIO->POWER = 0;
  SDIO->CLKCR = 0;
  SDIO->ARG = 0;
  SDIO->CMD = 0;
  SDIO->DTIMER = 0;
  SDIO->DLEN = 0;
  SDIO->DCTRL = 0;
  SDIO->MASK = 0;
  SDIO->ICR = 0xFFFFFFFFU;
#endif
  if (!enable) { __HAL_RCC_SDIO_CLK_DISABLE(); }
#else
#if defined(SDMMC1)
  if (obj->sd == SDMMC1) {
    if (enable) { __HAL_RCC_SDMMC1_CLK_ENABLE(); }
    __HAL_RCC_SDMMC1_FORCE_RESET();
    __HAL_RCC_SDMMC1_RELEASE_RESET();
    if (!enable) { __HAL_RCC_SDMMC1_CLK_DISABLE(); }
  }
#endif
#if defined(SDMMC2)
  if (obj->sd == SDMMC2) {
    if (enable) { __HAL_RCC_SDMMC2_CLK_ENABLE(); }
    __HAL_RCC_SDMMC2_FORCE_RESET();
    __HAL_RCC_SDMMC2_RELEASE_RESET();
    if (!enable) { __HAL_RCC_SDMMC2_CLK_DISABLE(); }
  }
#endif
#endif
}

/**
 * @brief Build the ordered list of configured data, command and clock pins.
 */
static void sd_signal_pins(sd_t *obj, PinName **pins)
{
  pins[0] = &obj->pin_d0; pins[1] = &obj->pin_d1;
  pins[2] = &obj->pin_d2; pins[3] = &obj->pin_d3;
  pins[4] = &obj->pin_d4; pins[5] = &obj->pin_d5;
  pins[6] = &obj->pin_d6; pins[7] = &obj->pin_d7;
  pins[8] = &obj->pin_cmd; pins[9] = &obj->pin_sck;
}

static const PinMap *const sd_maps[] = {
  PinMap_SD_DATA0, PinMap_SD_DATA1, PinMap_SD_DATA2, PinMap_SD_DATA3,
  PinMap_SD_DATA4, PinMap_SD_DATA5, PinMap_SD_DATA6, PinMap_SD_DATA7,
  PinMap_SD_CMD, PinMap_SD_CK
};

/**
 * @brief Test whether a signal index is needed for the configured bus width.
 */
static bool sd_pin_used(sd_t *obj, unsigned i)
{
  unsigned width = obj->busMode == SDIO_MODE_8B ? 8U : obj->busMode == SDIO_MODE_4B ? 4U : 1U;
  return i < width || i >= 8U;
}

/**
 * @brief Weak board hook to configure active signal pins.
 * @param obj Controller with resolved pins and bus width.
 * @param params Reserved context; unused by the default implementation.
 */
__weak void SDIO_MspInit(sd_t *obj, void *params)
{
  UNUSED(params);
  sd_clock(obj, true);
  PinName *pins[10];
  sd_signal_pins(obj, pins);
  for (unsigned i = 0; i < 10; ++i) {
    if (sd_pin_used(obj, i)) { pinmap_pinout(*pins[i], sd_maps[i]); }
  }
}

/**
 * @brief Weak board hook to release active signal pins.
 * @param obj Controller with resolved pins.
 * @param params Reserved context; unused by the default implementation.
 */
__weak void SDIO_MspDeInit(sd_t *obj, void *params)
{
  UNUSED(params);
  PinName *pins[10];
  sd_signal_pins(obj, pins);
  for (unsigned i = 0; i < 10; ++i) {
    if (sd_pin_used(obj, i) && *pins[i] != NC) {
      HAL_GPIO_DeInit(get_GPIO_Port(STM_PORT(*pins[i])), STM_GPIO_PIN(*pins[i]));
    }
  }
  sd_clock(obj, false);
}

/* Select from explicit pins before filling defaults. Every default is taken
 * from the selected controller, never blindly from entry zero of each map.
 */
/**
 * @brief Resolve unspecified PinMap signals and validate a common controller.
 */
static bool sd_select_pins(sd_t *obj)
{
  PinName *pins[10];
  sd_signal_pins(obj, pins);
  SD_TypeDef *instance = obj->requested_instance;
  for (unsigned i = 0; i < 10; ++i) {
    if (!sd_pin_used(obj, i) || *pins[i] == NC) { continue; }
    if (!sd_maps[i]) { return false; }
    SD_TypeDef *mapped = pinmap_peripheral(*pins[i], sd_maps[i]);
    if (sd_slot(mapped) < 0 || (instance && instance != mapped)) { return false; }
    instance = mapped;
  }
  if (!instance) { instance = sd_maps[0][0].peripheral; }
  if (sd_slot(instance) < 0) { return false; }
  for (unsigned i = 0; i < 10; ++i) {
    if (!sd_pin_used(obj, i)) { continue; }
    if (!sd_maps[i]) { return false; }
    if (*pins[i] == NC) {
      const PinMap *map = sd_maps[i];
      while (map->pin != NC && map->peripheral != instance) { ++map; }
      *pins[i] = map->pin;
    }
    if (*pins[i] == NC || pinmap_peripheral(*pins[i], sd_maps[i]) != instance) { return false; }
  }
  obj->sd = instance;
#if defined(SDIO)
  obj->irq = SDIO_IRQn;
#else
#if defined(SDMMC2)
  obj->irq = instance == SDMMC2 ? SDMMC2_IRQn : SDMMC1_IRQn;
#else
  obj->irq = SDMMC1_IRQn;
#endif
#endif
  return true;
}

/**
 * @brief Return the peripheral kernel input clock in Hz, not the divided card clock.
 * @param obj Controller used to select the clock source.
 */
uint32_t sd_getClkFreq(sd_t *obj)
{
#if defined(STM32H5xx)
  if (!obj || !obj->sd) { return 0; }
#if defined(SDMMC2)
  if (obj->sd == SDMMC2) { return HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_SDMMC2); }
#endif
  return HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_SDMMC1);
#elif defined(STM32F1xx)
  UNUSED(obj);
  return HAL_RCC_GetHCLKFreq();
#else
  UNUSED(obj);
#if defined(STM32F7xx)
  if (!obj || !obj->sd) { return 0; }
  if (obj->sd == SDMMC1 && __HAL_RCC_GET_SDMMC1_SOURCE() == RCC_SDMMC1CLKSOURCE_SYSCLK) {
    return HAL_RCC_GetSysClockFreq();
  }
#if defined(SDMMC2)
  if (obj->sd == SDMMC2 && __HAL_RCC_GET_SDMMC2_SOURCE() == RCC_SDMMC2CLKSOURCE_SYSCLK) {
    return HAL_RCC_GetSysClockFreq();
  }
#endif
#endif
#if defined(__HAL_RCC_GET_SDIO_SOURCE)
  if (__HAL_RCC_GET_SDIO_SOURCE() == RCC_SDIOCLKSOURCE_SYSCLK) { return HAL_RCC_GetSysClockFreq(); }
#endif
  uint32_t pll = RCC->PLLCFGR;
  uint32_t source = (pll & RCC_PLLCFGR_PLLSRC) ? HSE_VALUE : HSI_VALUE;
  uint32_t m = pll & RCC_PLLCFGR_PLLM;
  uint32_t n = (pll & RCC_PLLCFGR_PLLN) >> RCC_PLLCFGR_PLLN_Pos;
  uint32_t q = (pll & RCC_PLLCFGR_PLLQ) >> RCC_PLLCFGR_PLLQ_Pos;
#if defined(RCC_CLK48CLKSOURCE_PLLSAIP) || defined(RCC_CLK48SOURCE_PLLSAIP)
  /* Nonzero CLK48 mux selects PLLSAIP on these F4/F7 devices. */
  if (__HAL_RCC_GET_CLK48_SOURCE() != 0U) {
    pll = RCC->PLLSAICFGR;
#if defined(RCC_PLLSAICFGR_PLLSAIM)
    m = pll & RCC_PLLSAICFGR_PLLSAIM;
#endif
    n = (pll & RCC_PLLSAICFGR_PLLSAIN) >> RCC_PLLSAICFGR_PLLSAIN_Pos;
    q = (((pll & RCC_PLLSAICFGR_PLLSAIP) >> RCC_PLLSAICFGR_PLLSAIP_Pos) + 1U) * 2U;
    if (!(RCC->CR & RCC_CR_PLLSAIRDY)) { return 0; }
  } else
#elif defined(RCC_CLK48CLKSOURCE_PLLI2SQ)
  if (__HAL_RCC_GET_CLK48_SOURCE() == RCC_CLK48CLKSOURCE_PLLI2SQ) {
    pll = RCC->PLLI2SCFGR;
    m = pll & RCC_PLLI2SCFGR_PLLI2SM;
    n = (pll & RCC_PLLI2SCFGR_PLLI2SN) >> RCC_PLLI2SCFGR_PLLI2SN_Pos;
    q = (pll & RCC_PLLI2SCFGR_PLLI2SQ) >> RCC_PLLI2SCFGR_PLLI2SQ_Pos;
#if defined(RCC_PLLI2SCFGR_PLLI2SSRC)
    if (pll & RCC_PLLI2SCFGR_PLLI2SSRC) { source = EXTERNAL_CLOCK_VALUE; }
#endif
    if (!(RCC->CR & RCC_CR_PLLI2SRDY)) { return 0; }
  } else
#endif
  {
    if (!(RCC->CR & RCC_CR_PLLRDY)) { return 0; }
  }
  return (m && q) ? (uint32_t)(((uint64_t)source * n) / ((uint64_t)m * q)) : 0;
#endif
}

/**
 * @brief Configure the interrupt priority and enable its NVIC line.
 */
static void sd_irq_enable(IRQn_Type irq)
{
  HAL_NVIC_ClearPendingIRQ(irq);
  HAL_NVIC_SetPriority(irq, SDIO_IRQ_PRIORITY, 0);
  HAL_NVIC_EnableIRQ(irq);
}

#if SDIO_USE_EXTERNAL_DMA
/**
 * @brief Connect RX/TX DMA handles to the active media HAL handle.
 */
static void sd_link_dma(sd_t *obj)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) {
    __HAL_LINKDMA(&obj->mmc, hdmarx, obj->dma_rx);
    __HAL_LINKDMA(&obj->mmc, hdmatx, obj->dma_tx);
    return;
  }
#endif
  __HAL_LINKDMA(&obj->handle, hdmarx, obj->dma_rx);
  __HAL_LINKDMA(&obj->handle, hdmatx, obj->dma_tx);
}

/**
 * @brief Test external DMA activity; always false for internal DMA controllers.
 */
static bool sd_dma_busy(sd_t *obj)
{
  return obj->useDMA && (HAL_DMA_GetState(&obj->dma_rx) == HAL_DMA_STATE_BUSY ||
                        HAL_DMA_GetState(&obj->dma_tx) == HAL_DMA_STATE_BUSY);
}

/**
 * @brief Configure the controller-specific external RX/TX DMA resources.
 */
static HAL_StatusTypeDef sd_dma_init(sd_t *obj)
{
  __HAL_RCC_DMA2_CLK_ENABLE();
#if defined(STM32F1xx)
  obj->dma_rx.Instance = DMA2_Channel4;
  obj->dma_tx.Instance = DMA2_Channel4;
  obj->dma_rx_irq = DMA2_Channel4_IRQn;
  obj->dma_tx_irq = DMA2_Channel4_IRQn;
#else
  obj->dma_rx.Instance = DMA2_Stream3;
  obj->dma_tx.Instance = DMA2_Stream6;
  obj->dma_rx.Init.Channel = obj->dma_tx.Init.Channel = DMA_CHANNEL_4;
  obj->dma_rx_irq = DMA2_Stream3_IRQn;
  obj->dma_tx_irq = DMA2_Stream6_IRQn;
#if defined(STM32F7xx) && defined(SDMMC2)
  if (obj->sd == SDMMC2) {
    obj->dma_rx.Instance = DMA2_Stream0;
    obj->dma_tx.Instance = DMA2_Stream5;
    obj->dma_rx.Init.Channel = obj->dma_tx.Init.Channel = DMA_CHANNEL_11;
    obj->dma_rx_irq = DMA2_Stream0_IRQn;
    obj->dma_tx_irq = DMA2_Stream5_IRQn;
  }
#endif
#endif
  DMA_HandleTypeDef *handles[] = {&obj->dma_rx, &obj->dma_tx};
  for (unsigned i = 0; i < 2; ++i) {
    DMA_HandleTypeDef *dma = handles[i];
    dma->Init.Direction = i == 0 ? DMA_PERIPH_TO_MEMORY : DMA_MEMORY_TO_PERIPH;
    dma->Init.PeriphInc = DMA_PINC_DISABLE;
    dma->Init.MemInc = DMA_MINC_ENABLE;
    dma->Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
    dma->Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
    dma->Init.Priority = DMA_PRIORITY_VERY_HIGH;
#if defined(STM32F1xx)
    dma->Init.Mode = DMA_NORMAL;
#else
    dma->Init.Mode = DMA_PFCTRL;
    dma->Init.FIFOMode = DMA_FIFOMODE_ENABLE;
    dma->Init.FIFOThreshold = DMA_FIFO_THRESHOLD_FULL;
    dma->Init.MemBurst = DMA_MBURST_INC4;
    dma->Init.PeriphBurst = DMA_PBURST_INC4;
#endif
    if (HAL_DMA_Init(dma) != HAL_OK) { return HAL_ERROR; }
  }
  sd_link_dma(obj);
  sd_irq_enable(obj->dma_rx_irq);
  sd_irq_enable(obj->dma_tx_irq);
  return HAL_OK;
}
#else
/** @brief Internal DMA needs no separate external DMA state query. */
static bool sd_dma_busy(sd_t *obj) { UNUSED(obj); return false; }
#endif

/* F7 DMA is not cache coherent. DMA buffers cover whole cache lines so
 * maintenance cannot corrupt adjacent objects. Track RX until it is idle.
 */
/**
 * @brief Invalidate completed RX CPU D-cache lines and release RX tracking.
 * @note This maintains CPU cache coherency; it does not manage filesystem pages.
 */
static void sd_cache_finish(sd_t *obj)
{
  if (obj->rx_buffer) {
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    if (SCB->CCR & SCB_CCR_DC_Msk) {
      SCB_InvalidateDCache_by_Addr((uint32_t *)obj->rx_buffer, (int32_t)obj->rx_bytes);
    }
#endif
    obj->rx_buffer = NULL;
    obj->rx_bytes = 0;
  }
}

/**
 * @brief Stop peripheral/DMA activity before releasing buffers and preserve HAL errors.
 */
static void sd_abort_transfer(sd_t *obj)
{
  uint32_t error = sd_getError(obj);
  HAL_NVIC_DisableIRQ(obj->irq);
#if SDIO_USE_EXTERNAL_DMA
  if (obj->dma_rx.Instance) { HAL_NVIC_DisableIRQ(obj->dma_rx_irq); }
  if (obj->dma_tx.Instance) { HAL_NVIC_DisableIRQ(obj->dma_tx_irq); }
  sd_link_dma(obj);
#endif
  SD_CALL(obj, Abort);
#if SDIO_USE_EXTERNAL_DMA
  if (obj->dma_rx.Instance && HAL_DMA_GetState(&obj->dma_rx) == HAL_DMA_STATE_BUSY) { HAL_DMA_Abort(&obj->dma_rx); }
  if (obj->dma_tx.Instance && HAL_DMA_GetState(&obj->dma_tx) == HAL_DMA_STATE_BUSY) { HAL_DMA_Abort(&obj->dma_tx); }
  if (obj->dma_rx.Instance) { HAL_NVIC_ClearPendingIRQ(obj->dma_rx_irq); }
  if (obj->dma_tx.Instance) { HAL_NVIC_ClearPendingIRQ(obj->dma_tx_irq); }
  if (obj->initialized) {
    HAL_NVIC_EnableIRQ(obj->dma_rx_irq);
    HAL_NVIC_EnableIRQ(obj->dma_tx_irq);
  }
#endif
  *sd_error(obj) |= error;
#if SDIO_USE_EXTERNAL_DMA
  sd_stream_clear(obj); // HAL Abort sent CMD12 if the card was still receiving.
#endif
  HAL_NVIC_ClearPendingIRQ(obj->irq);
  sd_cache_finish(obj);
#if SDIO_LOG_CAPACITY > 0
  if (obj->log_pending) {
    sd_log_record(obj, obj->log_operation, SD_LOG_ABORT, obj->log_address, obj->log_blocks, SD_ERROR);
  }
#endif
  if (obj->initialized) { HAL_NVIC_EnableIRQ(obj->irq); }
}

#if SDIO_USE_EXTERNAL_DMA
#if defined(SDIO)
#define SD_LL(name) SDIO_##name
#define SD_LL_RX SDIO_TRANSFER_DIR_TO_SDIO
#else
#define SD_LL(name) SDMMC_##name
#define SD_LL_RX SDMMC_TRANSFER_DIR_TO_SDMMC
#endif

/* Legacy F1/F2/F4/F7 HALs do not expose SD High Speed negotiation. Read
 * CMD6's fixed 64-byte switch status in polling mode at the safe clock.
 * No CMD16 is needed: CMD6 has a fixed data length independent of blocks.
 */
/**
 * @brief Read the fixed 64-byte SD CMD6 switch status at the safe clock.
 */
static uint32_t sd_switch_status(sd_t *obj, uint32_t argument, uint32_t words[16])
{
  SD_LL(DataInitTypeDef) data = {0};
  obj->sd->DCTRL = 0;
  obj->sd->ICR = SD_LL(STATIC_FLAGS);
  data.DataTimeOut = SDMMC_DATATIMEOUT;
  data.DataLength = 64;
  data.DataBlockSize = SD_LL(DATABLOCK_SIZE_64B);
  data.TransferDir = SD_LL_RX;
  data.TransferMode = SD_LL(TRANSFER_MODE_BLOCK);
  data.DPSM = SD_LL(DPSM_ENABLE);
  if (SD_LL(ConfigData)(obj->sd, &data) != HAL_OK) { return HAL_SD_ERROR_PARAM; }
  uint32_t error = SDMMC_CmdSwitch(obj->sd, argument);
  uint32_t start = HAL_GetTick();
  unsigned count = 0;
  while (error == HAL_SD_ERROR_NONE) {
    uint32_t flags = obj->sd->STA;
    if (flags & SD_LL(FLAG_DTIMEOUT)) { error = HAL_SD_ERROR_DATA_TIMEOUT; break; }
    if (flags & SD_LL(FLAG_DCRCFAIL)) { error = HAL_SD_ERROR_DATA_CRC_FAIL; break; }
    if (flags & SD_LL(FLAG_RXOVERR)) { error = HAL_SD_ERROR_RX_OVERRUN; break; }
    if (flags & SD_LL(FLAG_RXDAVL)) {
      if (count >= 16U) { error = HAL_SD_ERROR_RX_OVERRUN; break; }
      words[count++] = SD_LL(ReadFIFO)(obj->sd);
    } else if (flags & SD_LL(FLAG_DATAEND)) {
      if (count != 16U) { error = HAL_SD_ERROR_DATA_TIMEOUT; }
      break;
    }
    if ((HAL_GetTick() - start) >= SD_TRANSFER_TIMEOUT) { error = HAL_SD_ERROR_TIMEOUT; break; }
  }
  obj->sd->DCTRL = 0;
  obj->sd->ICR = SD_LL(STATIC_FLAGS);
  return error;
}

/**
 * @brief Extract one protocol-order byte from the CMD6 response words.
 */
static uint8_t sd_status_byte(const uint32_t words[16], unsigned byte)
{
  return (uint8_t)(words[byte / 4U] >> ((byte % 4U) * 8U));
}

/**
 * @brief Query and select SD High Speed through CMD6.
 */
static uint32_t sd_high_speed(sd_t *obj)
{
  uint32_t words[16];
  if (!(obj->handle.SdCard.Class & (1U << 10U))) { return HAL_SD_ERROR_UNSUPPORTED_FEATURE; }
  uint32_t start = HAL_GetTick();
  uint32_t error;
  do {
    error = sd_switch_status(obj, 0x00FFFFF1U, words); // check function group 1, High Speed
    if (error) { return error; }
    if (!(sd_status_byte(words, 13) & 2U)) { return HAL_SD_ERROR_UNSUPPORTED_FEATURE; }
    if (sd_status_byte(words, 17) < 1U || !(sd_status_byte(words, 29) & 2U)) { break; }
    if ((HAL_GetTick() - start) >= SD_TRANSFER_TIMEOUT) { return HAL_SD_ERROR_TIMEOUT; }
  } while (true);
  error = sd_switch_status(obj, 0x80FFFFF1U, words); // select High Speed
  if (error) { return error; }
  if ((sd_status_byte(words, 16) & 0x0FU) != 1U) { return HAL_SD_ERROR_UNSUPPORTED_FEATURE; }
  start = HAL_GetTick();
  while (!sd_card_ready(obj)) {
    if (sd_getError(obj)) { return sd_getError(obj); }
    if ((HAL_GetTick() - start) >= SD_TRANSFER_TIMEOUT) { return HAL_SD_ERROR_TIMEOUT; }
  }
  return HAL_SD_ERROR_NONE;
}
#endif

/**
 * @brief Negotiate SD or MMC high-speed timing before raising the data clock.
 */
static uint32_t sd_negotiate_high_speed(sd_t *obj, uint32_t actual)
{
#if defined(HAL_MMC_MODULE_ENABLED)
  if (obj->isMMC) {
    // EXT_CSD DEVICE_TYPE byte 196 advertises SDR 26 MHz (bit0) and
    // SDR 52 MHz (bit1). HS_TIMING byte 185 must be switched before raising CK.
    if (HAL_MMC_GetCardExtCSD(&obj->mmc, obj->mmc.Ext_CSD, SD_TRANSFER_TIMEOUT) != HAL_OK) {
      return sd_getError(obj) ? sd_getError(obj) : HAL_SD_ERROR_UNSUPPORTED_FEATURE;
    }
    uint32_t type = obj->mmc.Ext_CSD[49] & 0xFFU;
    if (!(type & 2U) && (!(type & 1U) || actual > 26000000U)) { return HAL_SD_ERROR_UNSUPPORTED_FEATURE; }
    uint32_t error = SDMMC_CmdSwitch(obj->sd, 0x03B90100U);
    uint32_t start = HAL_GetTick();
    while (!error) {
      error = SDMMC_CmdSendStatus(obj->sd, obj->mmc.MmcCard.RelCardAdd << 16U);
      if (error) { break; }
      uint32_t response = obj->sd->RESP1;
      if (response & 0x80U) { return HAL_SD_ERROR_UNSUPPORTED_FEATURE; }
      if ((response & 0x100U) && ((response >> 9U) & 0x0FU) == 4U) { return HAL_SD_ERROR_NONE; }
      if ((HAL_GetTick() - start) >= SD_TRANSFER_TIMEOUT) { return HAL_SD_ERROR_TIMEOUT; }
    }
    return error;
  }
#else
  UNUSED(actual);
#endif
#if SDIO_USE_IDMA
  return HAL_SD_ConfigSpeedBusOperation(&obj->handle, SDMMC_SPEED_MODE_HIGH) == HAL_OK ?
    HAL_SD_ERROR_NONE : (sd_getError(obj) ? sd_getError(obj) : HAL_SD_ERROR_UNSUPPORTED_FEATURE);
#else
  return sd_high_speed(obj);
#endif
}

/**
 * @brief Resolve resources, initialize media safely and apply the negotiated clock.
 */
static sd_status_e sd_init_media(sd_t *obj, uint32_t speed, SDIOMode mode, uint8_t dmaEnabled, bool mmc)
{
  if (!obj) { return SD_ERROR; }
  sd_release(obj);
  obj->isMMC = false;
#if defined(HAL_MMC_MODULE_ENABLED)
  obj->isMMC = mmc;
#else
  if (mmc) { obj->handle.ErrorCode = HAL_SD_ERROR_UNSUPPORTED_FEATURE; return SD_ERROR; }
#endif
  if (!speed || speed > (mmc ? SDIO_SPEED_CLOCK_MMC_HIGH : SDIO_SPEED_CLOCK_SD_HIGH) ||
      (mode == SDIO_MODE_1B && speed > 25000000U) ||
      (mode != SDIO_MODE_1B && mode != SDIO_MODE_4B && mode != SDIO_MODE_8B) ||
      (mode == SDIO_MODE_8B && !mmc)) {
    *sd_error(obj) = HAL_SD_ERROR_PARAM;
    return SD_ERROR;
  }
  obj->busMode = mode;
  obj->useDMA = dmaEnabled != 0;
  obj->requested_clock = speed;
  if (!sd_select_pins(obj)) { *sd_error(obj) = HAL_SD_ERROR_PARAM; return SD_ERROR; }
  int slot = sd_slot(obj->sd);
  if (sd_owner[slot] && sd_owner[slot] != obj) { *sd_error(obj) = HAL_SD_ERROR_BUSY; return SD_ERROR; }
  if (obj->SD_detect_gpio_port && !sd_isDetected(obj)) { *sd_error(obj) = HAL_SD_ERROR_TIMEOUT; return SD_ERROR; }

  uint32_t clock = sd_getClkFreq(obj);
  // Identify and configure width at <=25 MHz. Keep the target divider
  // separate until the medium confirms High Speed mode.
  uint32_t safe_speed = speed < 25000000U ? speed : 25000000U;
  SD_InitTypeDef init = {0};
#if defined(SDIO)
  init.ClockEdge = SDIO_CLOCK_EDGE_RISING;
  init.ClockBypass = SDIO_CLOCK_BYPASS_DISABLE;
  init.ClockPowerSave = SDIO_CLOCK_POWER_SAVE_DISABLE;
  init.HardwareFlowControl = SDIO_HARDWARE_FLOW_CONTROL_DISABLE;
#else
  init.ClockEdge = SDMMC_CLOCK_EDGE_RISING;
#if defined(SDMMC_CLOCK_BYPASS_DISABLE)
  init.ClockBypass = SDMMC_CLOCK_BYPASS_DISABLE;
#endif
  init.ClockPowerSave = SDMMC_CLOCK_POWER_SAVE_DISABLE;
  init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_DISABLE;
#endif
  init.BusWide = SD_BUS_WIDE_1B;
#if SDIO_USE_IDMA
  uint32_t divisor = clock <= safe_speed ? 0U : clock / (2U * safe_speed) + ((clock % (2U * safe_speed)) != 0U);
  if (!clock || divisor > 1023U) { *sd_error(obj) = HAL_SD_ERROR_PARAM; return SD_ERROR; }
  init.ClockDiv = divisor;
#if (USE_SD_TRANSCEIVER != 0U) || (USE_SDIO_TRANSCEIVER != 0U)
  init.TranceiverPresent = SDMMC_TRANSCEIVER_NOT_PRESENT;
#endif
#else
  uint32_t divisor = clock / safe_speed + ((clock % safe_speed) != 0U);
#if defined(STM32F1xx)
  /* The F1 HAL in this core derives its identification divider from HCLK. */
  bool init_clock_ok = clock <= 72000000U;
#else
  /* The legacy HAL uses a fixed 118 divider for card identification. */
  bool init_clock_ok = clock <= 48000000U;
#endif
  if (!clock || !init_clock_ok || divisor > 257U) { *sd_error(obj) = HAL_SD_ERROR_PARAM; return SD_ERROR; }
  init.ClockDiv = divisor > 2U ? divisor - 2U : 0U;
#endif
  obj->handle.Instance = obj->sd;
  obj->handle.Init = init;
#if defined(HAL_MMC_MODULE_ENABLED)
  obj->mmc.Instance = obj->sd;
  obj->mmc.Init = init;
#endif
  sd_owner[slot] = obj;
  SDIO_MspInit(obj, NULL);
#if defined(STM32F4xx)
  /* Programming resets the host but leaves the card powered, potentially
   * in a multi-block transfer. Stop that transfer before HAL's CMD0/CMD8
   * identification sequence; an idle card may reject CMD12 harmlessly. */
  SD_InitTypeDef recovery = init;
  recovery.ClockDiv = SDIO_INIT_CLK_DIV;
  recovery.BusWide = SDIO_BUS_WIDE_1B;
  (void)SDIO_Init(obj->sd, recovery);
  (void)SDIO_PowerState_ON(obj->sd);
  sd_enable_clock(obj->sd);
  HAL_Delay(2);
  (void)SDMMC_CmdStopTransfer(obj->sd);
  obj->sd->ICR = SDIO_STATIC_FLAGS;
#endif
  if (SD_CALL(obj, Init) != HAL_OK) { goto fail; }
  if (mode != SDIO_MODE_1B && SD_CALL(obj, ConfigWideBusOperation,
      mode == SDIO_MODE_8B ? SD_BUS_WIDE_8B : SD_BUS_WIDE_4B) != HAL_OK) { goto fail; }
  SD_InitTypeDef target = init;
  target.BusWide = mode == SDIO_MODE_8B ? SD_BUS_WIDE_8B : mode == SDIO_MODE_4B ? SD_BUS_WIDE_4B : SD_BUS_WIDE_1B;
#if SDIO_USE_IDMA
  target.ClockDiv = clock <= speed ? 0U : clock / (2U * speed) + ((clock % (2U * speed)) != 0U);
  uint32_t actual = target.ClockDiv ? clock / (2U * target.ClockDiv) : clock;
#else
  // Legacy SDIO/SDMMC can bypass the divider, up to the host's 48 MHz
  // SDR limit. Otherwise the minimum divisor is two.
  if (clock <= speed && clock <= 48000000U) {
#if defined(SDIO)
    target.ClockBypass = SDIO_CLOCK_BYPASS_ENABLE;
#else
    target.ClockBypass = SDMMC_CLOCK_BYPASS_ENABLE;
#endif
    target.ClockDiv = 0;
  } else {
    uint32_t target_divisor = clock / speed + ((clock % speed) != 0U);
    target.ClockDiv = target_divisor > 2U ? target_divisor - 2U : 0U;
  }
  uint32_t actual = target.ClockBypass ? clock : clock / (target.ClockDiv + 2U);
#endif
  if (actual > 25000000U) {
    uint32_t error = sd_negotiate_high_speed(obj, actual);
    if (error) { *sd_error(obj) |= error; goto fail; }
    obj->high_speed = true;
  }
  obj->handle.Init = target;
#if defined(HAL_MMC_MODULE_ENABLED)
  obj->mmc.Init = target;
#endif
#if defined(SDIO)
  if (SDIO_Init(obj->sd, target) != HAL_OK) { *sd_error(obj) |= HAL_SD_ERROR_PARAM; goto fail; }
#else
  if (SDMMC_Init(obj->sd, target) != HAL_OK) { *sd_error(obj) |= HAL_SD_ERROR_PARAM; goto fail; }
#if SDIO_USE_IDMA
  if (obj->high_speed) { SET_BIT(obj->sd->CLKCR, SDMMC_CLKCR_BUSSPEED); }
#endif
#endif
  if (obj->useDMA) {
#if SDIO_USE_EXTERNAL_DMA
    if (sd_dma_init(obj) != HAL_OK) { *sd_error(obj) |= HAL_SD_ERROR_DMA; goto fail; }
#endif
    sd_irq_enable(obj->irq);
  }
#if SDIO_USE_EXTERNAL_DMA
  sd_stream_clear(obj);
#endif
  obj->initialized = true;
  // Read back the controller configuration: some HALs adjust it while
  // negotiating the bus width or the medium's operating speed.
#if defined(SDIO)
  uint32_t active_div = obj->sd->CLKCR & SDIO_CLKCR_CLKDIV;
#else
  uint32_t active_div = obj->sd->CLKCR & SDMMC_CLKCR_CLKDIV;
#endif
#if SDIO_USE_IDMA
  obj->actual_clock = active_div ? clock / (2U * active_div) : clock;
#else
#if defined(SDIO)
  obj->actual_clock = (obj->sd->CLKCR & SDIO_CLKCR_BYPASS) ? clock : clock / (active_div + 2U);
#else
  obj->actual_clock = (obj->sd->CLKCR & SDMMC_CLKCR_BYPASS) ? clock : clock / (active_div + 2U);
#endif
#endif
  return SD_OK;
fail: {
    uint32_t error = sd_getError(obj);
    sd_log_record(obj, SD_LOG_INIT, SD_LOG_FAILURE, 0, 0, SD_ERROR);
    sd_release(obj);
    *sd_error(obj) = error;
    return SD_ERROR;
  }
}

/**
 * @brief Initialize SD media; eight-bit mode selects MMC initialization.
 * @param obj Controller configuration and runtime state.
 * @param speed Requested maximum data clock in Hz.
 * @param mode Bus width.
 * @param dmaEnabled Nonzero enables DMA.
 * @return SD_OK on success, SD_ERROR on initialization failure.
 */
sd_status_e sd_init(sd_t *obj, uint32_t speed, SDIOMode mode, uint8_t dmaEnabled)
{
  sd_status_e status = sd_init_media(obj, speed, mode, dmaEnabled, mode == SDIO_MODE_8B);
  sd_log_record(obj, SD_LOG_INIT, SD_LOG_COMPLETE, 0, 0, status);
  return status;
}

/**
 * @brief Initialize MMC/eMMC explicitly.
 * @param obj Controller configuration and runtime state.
 * @param speed Requested maximum data clock in Hz.
 * @param mode One-, four- or eight-bit bus mode.
 * @param dmaEnabled Nonzero enables DMA.
 * @return SD_OK on success, SD_ERROR on failure, including missing HAL MMC support.
 */
sd_status_e sd_init_mmc(sd_t *obj, uint32_t speed, SDIOMode mode, uint8_t dmaEnabled)
{
  sd_status_e status = sd_init_media(obj, speed, mode, dmaEnabled, true);
  sd_log_record(obj, SD_LOG_INIT, SD_LOG_COMPLETE, 0, 0, status);
  return status;
}

/**
 * @brief Release owned hardware and interrupts, including partial initialization.
 */
static void sd_release(sd_t *obj)
{
  if (!obj) { return; }
  int slot = sd_slot(obj->sd);
  if (slot >= 0 && sd_owner[slot] == obj) {
    obj->initialized = false;
    if (obj->useDMA) {
      HAL_NVIC_DisableIRQ(obj->irq);
#if SDIO_USE_EXTERNAL_DMA
      if (sd_hal_busy(obj) || sd_dma_busy(obj) || obj->stream_open || obj->stream_transfer) { sd_abort_transfer(obj); }
#else
      if (sd_hal_busy(obj) || sd_dma_busy(obj)) { sd_abort_transfer(obj); }
#endif
#if SDIO_USE_EXTERNAL_DMA
      if (obj->dma_rx.Instance) {
        HAL_NVIC_DisableIRQ(obj->dma_rx_irq);
        HAL_DMA_DeInit(&obj->dma_rx);
        HAL_NVIC_ClearPendingIRQ(obj->dma_rx_irq);
      }
      if (obj->dma_tx.Instance) {
        HAL_NVIC_DisableIRQ(obj->dma_tx_irq);
        HAL_DMA_DeInit(&obj->dma_tx);
        HAL_NVIC_ClearPendingIRQ(obj->dma_tx_irq);
      }
#endif
      HAL_NVIC_ClearPendingIRQ(obj->irq);
    }
    sd_log_finish(obj, SD_ERROR);
    HAL_StatusTypeDef status = SD_CALL(obj, DeInit);
    sd_log_record(obj, SD_LOG_END, SD_LOG_COMPLETE, 0, 0, status == HAL_OK ? SD_OK : SD_ERROR);
    sd_cache_finish(obj);
    SDIO_MspDeInit(obj, NULL);
    sd_owner[slot] = NULL;
  }
#if SDIO_USE_EXTERNAL_DMA
  obj->handle.hdmarx = obj->handle.hdmatx = NULL;
#if defined(HAL_MMC_MODULE_ENABLED)
  obj->mmc.hdmarx = obj->mmc.hdmatx = NULL;
#endif
#endif
  obj->handle.State = HAL_SD_STATE_RESET;
#if defined(HAL_MMC_MODULE_ENABLED)
  obj->mmc.State = HAL_MMC_STATE_RESET;
#endif
  obj->initialized = false;
  obj->sd = NULL;
  obj->actual_clock = 0;
  obj->high_speed = false;
}

/**
 * @brief Abort activity and release peripheral, DMA, pins and controller ownership.
 * @param obj Controller to release; null is allowed.
 */
void sd_deinit(sd_t *obj)
{
  sd_release(obj);
  sd_detachDetectionInterrupt(obj);
}

/**
 * @brief Poll HAL, DMA and card readiness, finishing RX cache maintenance and logging.
 * @param obj Controller to poll.
 * @return True while busy; false also on error or an uninitialized controller.
 * @note Inspect sd_getError() to distinguish completion from failure.
 */
bool sd_isBusy(sd_t *obj)
{
  if (!obj || !obj->initialized) { return false; }
  if (sd_hal_busy(obj) || sd_dma_busy(obj)) { return true; }
  sd_cache_finish(obj);
  if (sd_getError(obj) != HAL_SD_ERROR_NONE) { sd_log_finish(obj, SD_ERROR); return false; }
  bool ready = sd_card_ready(obj);
  if (ready || sd_getError(obj) != HAL_SD_ERROR_NONE) {
    sd_log_finish(obj, sd_getError(obj) == HAL_SD_ERROR_NONE ? SD_OK : SD_ERROR);
  }
  return sd_getError(obj) == HAL_SD_ERROR_NONE && !ready;
}

/**
 * @brief Wait for transfer completion and card readiness; abort DMA on timeout.
 * @param obj Initialized controller.
 * @param timeout Maximum wait in milliseconds.
 * @return SD_OK, SD_TIMEOUT or SD_ERROR.
 */
sd_status_e sd_wait(sd_t *obj, uint32_t timeout)
{
  if (!obj || !obj->initialized) { return SD_ERROR; }
  uint32_t start = HAL_GetTick();
  while (sd_isBusy(obj)) {
    if ((HAL_GetTick() - start) >= timeout) {
      if (obj->useDMA) { sd_abort_transfer(obj); }
      *sd_error(obj) |= HAL_SD_ERROR_TIMEOUT;
      sd_log_finish(obj, SD_TIMEOUT);
      return SD_TIMEOUT;
    }
  }
  return sd_getError(obj) == HAL_SD_ERROR_NONE ? SD_OK : SD_ERROR;
}

/**
 * @brief Validate range, alignment, DMA limits and readiness before submission.
 */
static bool sd_valid_transfer(sd_t *obj, const void *buffer, uint32_t address, uint32_t blocks)
{
  if (!obj || !obj->initialized || sd_hal_busy(obj) || sd_dma_busy(obj)) { return false; }
  sd_cache_finish(obj);
  if (!buffer || ((uintptr_t)buffer & 3U) || !blocks || blocks > 65535U ||
      (SDIO_USE_EXTERNAL_DMA && obj->useDMA && blocks > 511U)) {
    *sd_error(obj) = HAL_SD_ERROR_PARAM; return false;
  }
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
  if (obj->useDMA && ((uintptr_t)buffer & 31U)) { *sd_error(obj) = HAL_SD_ERROR_PARAM; return false; }
#endif
  uint32_t count = sd_block_count(obj);
  if (address >= count || blocks > count - address) { *sd_error(obj) = HAL_SD_ERROR_ADDR_OUT_OF_RANGE; return false; }
#if defined(STM32F4xx)
  if (obj->useDMA && (uintptr_t)buffer >= 0x10000000U && (uintptr_t)buffer < 0x10010000U) {
    *sd_error(obj) = HAL_SD_ERROR_PARAM; return false;
  }
#endif
#if SDIO_USE_EXTERNAL_DMA
  if (obj->useDMA) {
    if (HAL_DMA_GetState(&obj->dma_rx) != HAL_DMA_STATE_READY || HAL_DMA_GetState(&obj->dma_tx) != HAL_DMA_STATE_READY) { return false; }
    sd_link_dma(obj);
  }
#endif
  bool ready = sd_card_ready(obj);
  if (ready) { sd_log_finish(obj, sd_getError(obj) == HAL_SD_ERROR_NONE ? SD_OK : SD_ERROR); }
  return ready;
}

/**
 * @brief Read consecutive 512-byte logical sectors.
 * @param obj Initialized controller.
 * @param[out] buffer Destination of at least blocks * 512 bytes.
 * @param address First logical sector.
 * @param blocks Sector count; 1..511 for external DMA, otherwise 1..65535.
 * @return SD_OK on DMA acceptance or blocking completion; otherwise an error status.
 * @note Buffers must be four-byte aligned (32 for Cortex-M7 DMA) and DMA-accessible.
 * Keep DMA buffers untouched until sd_wait() completes successfully.
 */
sd_status_e sd_read(sd_t *obj, uint8_t *buffer, uint32_t address, uint32_t blocks)
{
  if (!sd_valid_transfer(obj, buffer, address, blocks)) {
    sd_log_record(obj, SD_LOG_READ, SD_LOG_FAILURE, address, blocks, SD_ERROR); return SD_ERROR;
  }
  if (obj->useDMA) {
    obj->rx_buffer = buffer;
    obj->rx_bytes = blocks * 512U;
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    if (SCB->CCR & SCB_CCR_DC_Msk) { SCB_CleanInvalidateDCache_by_Addr((uint32_t *)buffer, (int32_t)obj->rx_bytes); }
#endif
  }
  HAL_StatusTypeDef status = obj->useDMA ? SD_CALL(obj, ReadBlocks_DMA, buffer, address, blocks) :
    SD_CALL(obj, ReadBlocks, buffer, address, blocks, SD_TRANSFER_TIMEOUT);
  sd_log_submit(obj, SD_LOG_READ, address, blocks, status == HAL_OK ? SD_OK : SD_ERROR);
  if (status != HAL_OK) {
    if (obj->useDMA) { sd_abort_transfer(obj); }
    return SD_ERROR;
  }
  return obj->useDMA ? SD_OK : sd_wait(obj, SD_TRANSFER_TIMEOUT);
}

/**
 * @brief Write consecutive 512-byte logical sectors.
 * @param obj Initialized controller.
 * @param[in] buffer Source of at least blocks * 512 bytes.
 * @param address First logical sector.
 * @param blocks Sector count; 1..511 for external DMA, otherwise 1..65535.
 * @return SD_OK on DMA acceptance or blocking completion; otherwise an error status.
 * @note Alignment and lifetime requirements match sd_read(). Keep the source
 * unchanged until transfer and card programming complete.
 */
sd_status_e sd_write(sd_t *obj, const uint8_t *buffer, uint32_t address, uint32_t blocks)
{
  if (!sd_valid_transfer(obj, buffer, address, blocks)) {
    sd_log_record(obj, SD_LOG_WRITE, SD_LOG_FAILURE, address, blocks, SD_ERROR); return SD_ERROR;
  }
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
  if (obj->useDMA && (SCB->CCR & SCB_CCR_DC_Msk)) { SCB_CleanDCache_by_Addr((uint32_t *)buffer, (int32_t)(blocks * 512U)); }
#endif
  HAL_StatusTypeDef status = obj->useDMA ? SD_CALL(obj, WriteBlocks_DMA, (uint8_t *)buffer, address, blocks) :
    SD_CALL(obj, WriteBlocks, (uint8_t *)buffer, address, blocks, SD_TRANSFER_TIMEOUT);
  sd_log_submit(obj, SD_LOG_WRITE, address, blocks, status == HAL_OK ? SD_OK : SD_ERROR);
  if (status != HAL_OK) {
    if (obj->useDMA) { sd_abort_transfer(obj); }
    return SD_ERROR;
  }
  return obj->useDMA ? SD_OK : sd_wait(obj, SD_TRANSFER_TIMEOUT);
}

#if SDIO_USE_EXTERNAL_DMA
#if defined(SDIO)
#define SD_STREAM_DMAEN SDIO_DCTRL_DMAEN
#else
#define SD_STREAM_DMAEN SDMMC_DCTRL_DMAEN
#endif
#define SD_STREAM_IT (SD_LL(IT_DCRCFAIL) | SD_LL(IT_DTIMEOUT) | SD_LL(IT_TXUNDERR) | SD_LL(IT_DATAEND))
#define SD_STREAM_FLAGS (SD_LL(FLAG_DCRCFAIL) | SD_LL(FLAG_DTIMEOUT) | SD_LL(FLAG_TXUNDERR) | \
  SD_LL(FLAG_DATAEND) | SD_LL(FLAG_DBCKEND))

/**
 * @brief Forget open-stream state after an abort, release or reinitialization.
 */
static void sd_stream_clear(sd_t *obj)
{
  obj->stream_transfer = false;
  obj->stream_open = false;
  obj->stream_stopping = false;
  obj->stream_next = 0;
}

/** @brief DMA completion needs no action: DATAEND finishes the segment. */
static void sd_stream_dma_complete(DMA_HandleTypeDef *dma)
{
  UNUSED(dma);
}

/** @brief Record a TX DMA failure; the segment never reports success. */
static void sd_stream_dma_error(DMA_HandleTypeDef *dma)
{
  sd_t *obj = (sd_t *)dma->Parent; // The SD handle is the first member of sd_t.
  *sd_error(obj) |= HAL_SD_ERROR_DMA;
  obj->stream_transfer = false;
}

/**
 * @brief Finish one stream segment from the SDIO/SDMMC interrupt, without CMD12.
 */
static void sd_stream_irq(sd_t *obj)
{
  uint32_t flags = obj->sd->STA;
  uint32_t error = 0;
  if (flags & SD_LL(FLAG_DCRCFAIL)) { error |= HAL_SD_ERROR_DATA_CRC_FAIL; }
  if (flags & SD_LL(FLAG_DTIMEOUT)) { error |= HAL_SD_ERROR_DATA_TIMEOUT; }
  if (flags & SD_LL(FLAG_TXUNDERR)) { error |= HAL_SD_ERROR_TX_UNDERRUN; }
  if (!error && !(flags & SD_LL(FLAG_DATAEND))) { return; }
  obj->sd->MASK &= ~SD_STREAM_IT;
  obj->sd->ICR = SD_STREAM_FLAGS;
  obj->sd->DCTRL &= ~SD_STREAM_DMAEN;
  if (error) { *sd_error(obj) |= error; }
  obj->stream_transfer = false;
}
#endif

/**
 * @brief Start or continue an open-ended SD multiple-block write.
 * @param obj Initialized SD controller with external DMA.
 * @param[in] buffer Source of at least blocks * 512 bytes.
 * @param address First logical sector; equal to the stream's next sector when open.
 * @param blocks Sector count, 1..511.
 * @return SD_OK when the segment was accepted; SD_ERROR otherwise.
 */
sd_status_e sd_write_stream(sd_t *obj, const uint8_t *buffer, uint32_t address, uint32_t blocks)
{
#if SDIO_USE_IDMA
  UNUSED(obj);
  UNUSED(buffer);
  UNUSED(address);
  UNUSED(blocks);
  return SD_ERROR;
#else
  if (!obj || !obj->initialized || !obj->useDMA || obj->isMMC || obj->stream_transfer || obj->stream_stopping ||
      sd_dma_busy(obj) || sd_getError(obj) != HAL_SD_ERROR_NONE) {
    return SD_ERROR;
  }
  if (!buffer || ((uintptr_t)buffer & 3U) || !blocks || blocks > 511U) { return SD_ERROR; }
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
  if ((uintptr_t)buffer & 31U) { return SD_ERROR; }
#endif
#if defined(STM32F4xx)
  if ((uintptr_t)buffer >= 0x10000000U && (uintptr_t)buffer < 0x10010000U) { return SD_ERROR; } // CCM: no DMA.
#endif
  uint32_t count = sd_block_count(obj);
  if (address >= count || blocks > count - address) { return SD_ERROR; }
  bool continuing = obj->stream_open;
  if (continuing && address != obj->stream_next) { return SD_ERROR; }
  if (!continuing && (sd_hal_busy(obj) || !sd_card_ready(obj))) { return SD_ERROR; }
  if (HAL_DMA_GetState(&obj->dma_tx) != HAL_DMA_STATE_READY) { return SD_ERROR; }
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
  if (SCB->CCR & SCB_CCR_DC_Msk) { SCB_CleanDCache_by_Addr((uint32_t *)buffer, (int32_t)(blocks * 512U)); }
#endif
  sd_link_dma(obj);
  obj->dma_tx.XferCpltCallback = sd_stream_dma_complete;
  obj->dma_tx.XferHalfCpltCallback = NULL;
  obj->dma_tx.XferErrorCallback = sd_stream_dma_error;
  obj->dma_tx.XferAbortCallback = NULL;
  obj->sd->DCTRL = 0;
  obj->sd->ICR = SD_LL(STATIC_FLAGS);
  obj->stream_transfer = true;
  obj->sd->MASK |= SD_STREAM_IT;
  obj->sd->DCTRL |= SD_STREAM_DMAEN;
  if (HAL_DMA_Start_IT(&obj->dma_tx, (uint32_t)buffer, (uint32_t)&obj->sd->FIFO, blocks * 128U) != HAL_OK) {
    obj->sd->MASK &= ~SD_STREAM_IT;
    obj->sd->DCTRL = 0;
    obj->stream_transfer = false;
    *sd_error(obj) |= HAL_SD_ERROR_DMA;
    return SD_ERROR;
  }
  if (!continuing) {
    uint32_t cardAddress = obj->handle.SdCard.CardType == CARD_SDHC_SDXC ? address : address * 512U;
    uint32_t error = SDMMC_CmdWriteMultiBlock(obj->sd, cardAddress);
    if (error != HAL_SD_ERROR_NONE) {
      *sd_error(obj) |= error;
      sd_log_record(obj, SD_LOG_WRITE, SD_LOG_FAILURE, address, blocks, SD_ERROR);
      sd_abort_transfer(obj);
      return SD_ERROR;
    }
    obj->stream_open = true;
  }
  // Writes enable the DPSM only after CMD25's response; continuations send no command.
  SD_LL(DataInitTypeDef) data = {0};
  data.DataTimeOut = SDMMC_DATATIMEOUT;
  data.DataLength = blocks * 512U;
  data.DataBlockSize = SD_LL(DATABLOCK_SIZE_512B);
  data.TransferDir = SD_LL(TRANSFER_DIR_TO_CARD);
  data.TransferMode = SD_LL(TRANSFER_MODE_BLOCK);
  data.DPSM = SD_LL(DPSM_ENABLE);
  SD_LL(ConfigData)(obj->sd, &data);
  obj->stream_next = address + blocks;
  return SD_OK;
#endif
}

/**
 * @brief Test whether the current stream segment still owns its buffer.
 */
bool sd_stream_busy(sd_t *obj)
{
#if SDIO_USE_IDMA
  UNUSED(obj);
  return false;
#else
  if (!obj || !obj->initialized) { return false; }
  return obj->stream_transfer || sd_dma_busy(obj);
#endif
}

/**
 * @brief Report the next sector of an open write stream.
 */
bool sd_stream_next(const sd_t *obj, uint32_t *address)
{
#if SDIO_USE_IDMA
  UNUSED(obj);
  UNUSED(address);
  return false;
#else
  if (!obj || !obj->initialized || !obj->stream_open) { return false; }
  if (address) { *address = obj->stream_next; }
  return true;
#endif
}

/**
 * @brief Close an open write stream with CMD12 and wait, by polling, for card readiness.
 */
bool sd_stream_stop(sd_t *obj)
{
#if SDIO_USE_IDMA
  UNUSED(obj);
  return true;
#else
  if (!obj || !obj->initialized) { return true; }
  if (sd_stream_busy(obj)) { return false; }
  if (obj->stream_open) {
    obj->stream_open = false;
    uint32_t error = SDMMC_CmdStopTransfer(obj->sd);
    if (error != HAL_SD_ERROR_NONE) {
      *sd_error(obj) |= error;
      sd_log_record(obj, SD_LOG_WRITE, SD_LOG_FAILURE, obj->stream_next, 0, SD_ERROR);
      return true;
    }
    obj->stream_stopping = true;
  }
  if (obj->stream_stopping) {
    if (!sd_card_ready(obj) && sd_getError(obj) == HAL_SD_ERROR_NONE) { return false; }
    obj->stream_stopping = false;
  }
  return true;
#endif
}

/**
 * @brief Erase an inclusive range and wait for card readiness.
 * @param obj Initialized controller.
 * @param start_address First logical sector.
 * @param end_address Last logical sector.
 * @return SD_OK, SD_TIMEOUT or SD_ERROR.
 */
sd_status_e sd_erase(sd_t *obj, uint32_t start_address, uint32_t end_address)
{
  if (!obj || !obj->initialized || sd_hal_busy(obj) || sd_dma_busy(obj)) {
    sd_log_record(obj, SD_LOG_ERASE, SD_LOG_FAILURE, start_address, 0, SD_ERROR); return SD_ERROR;
  }
  if (start_address > end_address || end_address >= sd_block_count(obj)) {
    *sd_error(obj) = HAL_SD_ERROR_ADDR_OUT_OF_RANGE;
    sd_log_record(obj, SD_LOG_ERASE, SD_LOG_FAILURE, start_address, 0, SD_ERROR); return SD_ERROR;
  }
  if (!sd_card_ready(obj)) {
    sd_log_record(obj, SD_LOG_ERASE, SD_LOG_FAILURE, start_address, end_address - start_address + 1U, SD_ERROR); return SD_ERROR;
  }
  sd_log_finish(obj, sd_getError(obj) == HAL_SD_ERROR_NONE ? SD_OK : SD_ERROR);
  HAL_StatusTypeDef status = SD_CALL(obj, Erase, start_address, end_address);
  sd_log_submit(obj, SD_LOG_ERASE, start_address, end_address - start_address + 1U, status == HAL_OK ? SD_OK : SD_ERROR);
  if (status != HAL_OK) { return SD_ERROR; }
  return sd_wait(obj, SD_TRANSFER_TIMEOUT);
}

/**
 * @brief Configure a pull-up input for card detection and detach its previous EXTI.
 * @param obj Controller to configure.
 * @param pin Detection pin.
 * @param level Active level: zero for low, nonzero for high.
 * @return True if configuration succeeds.
 */
bool sd_setDetectionInput(sd_t *obj, PinName pin, uint32_t level)
{
  if (!obj || pin == NC) { return false; }
  GPIO_TypeDef *port = set_GPIO_Port_Clock(STM_PORT(pin));
  if (!port) { return false; }
  sd_detachDetectionInterrupt(obj);
  obj->pin_detect = pin;
  obj->SD_detect_gpio_port = port;
  obj->SD_detect_ll_gpio_pin = STM_LL_GPIO_PIN(pin);
  obj->SD_detect_level = level != 0;
#if defined(STM32F1xx)
  LL_GPIO_SetPinPull(port, obj->SD_detect_ll_gpio_pin, LL_GPIO_PULL_UP);
  LL_GPIO_SetPinMode(port, obj->SD_detect_ll_gpio_pin, LL_GPIO_MODE_INPUT);
#else
  LL_GPIO_SetPinMode(port, obj->SD_detect_ll_gpio_pin, LL_GPIO_MODE_INPUT);
  LL_GPIO_SetPinPull(port, obj->SD_detect_ll_gpio_pin, LL_GPIO_PULL_UP);
#endif
  return true;
}

/**
 * @brief Return whether the detection pin matches its configured active level.
 * @param obj Controller to inspect.
 * @return False when detection is unconfigured.
 */
bool sd_isDetected(sd_t *obj)
{
  return obj && obj->SD_detect_gpio_port &&
    (LL_GPIO_IsInputPinSet(obj->SD_detect_gpio_port, obj->SD_detect_ll_gpio_pin) != 0) == obj->SD_detect_level;
}

/**
 * @brief Dispatch a peripheral interrupt to its registered SD/MMC owner.
 */
static void sd_irq(unsigned slot)
{
  sd_t *obj = sd_owner[slot];
  if (obj && obj->useDMA) {
#ifdef AFATFS_DEBUG
    sd_debug_emit(obj, SD_DEBUG_SD_IRQ_ENTER);
#endif
#if SDIO_USE_EXTERNAL_DMA
    if (obj->stream_transfer) {
      sd_stream_irq(obj); // The HAL handler would send CMD12 at DATAEND.
    } else {
      SD_CALL(obj, IRQHandler);
    }
#else
    SD_CALL(obj, IRQHandler);
#endif
#ifdef AFATFS_DEBUG
    sd_debug_emit(obj, SD_DEBUG_SD_IRQ_EXIT);
#endif
  }
}

#if defined(SDIO)
/**
 * @brief Service the SDIO interrupt for its active owner.
 */
void SDIO_IRQHandler(void) { sd_irq(0); }
#endif
#if defined(SDMMC1)
/**
 * @brief Service the SDMMC1 interrupt for its active owner.
 */
void SDMMC1_IRQHandler(void) { sd_irq(0); }
#endif
#if defined(SDMMC2)
/**
 * @brief Service the SDMMC2 interrupt for its active owner.
 */
void SDMMC2_IRQHandler(void) { sd_irq(1); }
#endif

#if SDIO_USE_EXTERNAL_DMA
#ifdef AFATFS_DEBUG
/**
 * @brief Dispatch external DMA completion with optional debug observations.
 */
static void sd_dma_irq(sd_t *object, DMA_HandleTypeDef *dmaHandle, bool writing)
{
    sd_debug_emit(object, writing ? SD_DEBUG_DMA_TX_ENTER : SD_DEBUG_DMA_RX_ENTER);
    HAL_DMA_IRQHandler(dmaHandle);
    sd_debug_emit(object, writing ? SD_DEBUG_DMA_TX_EXIT : SD_DEBUG_DMA_RX_EXIT);
}
#else
#define sd_dma_irq(object, dmaHandle, writing) HAL_DMA_IRQHandler(dmaHandle)
#endif

#if defined(STM32F1xx)
/* CMSIS maps this name to Channel4_5 on high-density F103 devices. The
 * shared vector is reserved while SDIO DMA is enabled (including channel5).
 */
/**
 * @brief Service the DMA2_Channel4 interrupt for its active owner.
 */
void DMA2_Channel4_IRQHandler(void)
{
  sd_t *obj = sd_owner[0];
  if (obj && obj->useDMA) {
    if (HAL_DMA_GetState(&obj->dma_rx) == HAL_DMA_STATE_BUSY) { sd_dma_irq(obj, &obj->dma_rx, false); }
    else if (HAL_DMA_GetState(&obj->dma_tx) == HAL_DMA_STATE_BUSY) { sd_dma_irq(obj, &obj->dma_tx, true); }
  }
}
#else
/**
 * @brief Service the DMA2_Stream3 interrupt for its active owner.
 */
void DMA2_Stream3_IRQHandler(void)
{
  sd_t *obj = sd_owner[0];
  if (obj && obj->useDMA) { sd_dma_irq(obj, &obj->dma_rx, false); }
}
/**
 * @brief Service the DMA2_Stream6 interrupt for its active owner.
 */
void DMA2_Stream6_IRQHandler(void)
{
  sd_t *obj = sd_owner[0];
  if (obj && obj->useDMA) { sd_dma_irq(obj, &obj->dma_tx, true); }
}
#if defined(STM32F7xx) && defined(SDMMC2)
/**
 * @brief Service the DMA2_Stream0 interrupt for its active owner.
 */
void DMA2_Stream0_IRQHandler(void)
{
  sd_t *obj = sd_owner[1];
  if (obj && obj->useDMA) { sd_dma_irq(obj, &obj->dma_rx, false); }
}
/**
 * @brief Service the DMA2_Stream5 interrupt for its active owner.
 */
void DMA2_Stream5_IRQHandler(void)
{
  sd_t *obj = sd_owner[1];
  if (obj && obj->useDMA) { sd_dma_irq(obj, &obj->dma_tx, true); }
}
#endif
#endif
#endif

#endif // STM32_SDIO_ENABLED
