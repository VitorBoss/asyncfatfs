#pragma once

#include <stdbool.h>
#include <stdint.h>

// Platform-dependent SPI transactions, matching the transaction section of the
// supplied diskio.cpp. Implement these functions in C for the target board.
// Transfers complete before returning and must not retain their buffer pointers.
// The state machine bounds data transfers to 256 bytes per poll; this interface
// does not imply DMA or an asynchronous peripheral transfer.
#ifdef __cplusplus
extern "C" {
#endif

void sdcardSpi_portInit(void);
void sdcardSpi_portEnd(void);
void sdcardSpi_setClock(uint32_t frequency);
void sdcardSpi_chipSelect(bool selected);
uint32_t sdcardSpi_millis(void);
uint8_t xchg_spi(uint8_t value);
void xmit_spi_multi(const uint8_t *buffer, uint16_t count);
void rcvr_spi_multi(uint8_t *buffer, uint16_t count);

#ifdef __cplusplus
}
#endif
