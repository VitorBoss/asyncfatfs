#pragma once

#include <xc.h>
#include <stdbool.h>
#include <stdint.h>

// Reference board: dsPIC33EP512MU814, FCY=60 MHz, SPI3 RE0/RE1/RE2,
// card CS=RJ4. Call the firmware's init_spi3_B() once to configure PPS/GPIO
// and the SPI3 interrupt before starting the card. Do not reinitialize a bus
// already in use. A different board can supply SDCARD_DSPIC_BOARD_HEADER.
#ifndef SDCARD_DSPIC_FCY_HZ
#ifdef FCY
#define SDCARD_DSPIC_FCY_HZ FCY
#else
#define SDCARD_DSPIC_FCY_HZ 60000000UL
#endif
#endif

extern uint16_t SPI3_flags;
extern uint16_t SPI3_data_size;
extern uint8_t *volatile SPI3_rx_ptr;
extern volatile uint32_t millis_cnt;
extern uint32_t micros(void);
extern void SPI3_set(uint16_t settings);
extern void SPI3_write(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored);
extern void SPI3_read(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored);

#define SDCARD_DSPIC_CS_INIT() do { \
    _LATJ4 = 1; \
    _TRISJ4 = 0; \
} while (0)
#define SDCARD_DSPIC_CS(selected) (_LATJ4 = !(selected))
#define SDCARD_DSPIC_READ() ((uint16_t)SPI3BUF)
#define SDCARD_DSPIC_WRITE(value) (SPI3BUF = (value))
// Add other devices' asserted CS pins or reservation flags here if needed.
#define SDCARD_DSPIC_OTHER_BUSY() false
#define SDCARD_DSPIC_MICROS() micros()

static inline uint32_t sdcardSpi_boardMillis(void)
{
    uint16_t upper;
    uint32_t value;
    // Stable read of a timer ISR's 32-bit counter on a 16-bit CPU.
    do {
        upper = (uint16_t)(millis_cnt >> 16);
        value = millis_cnt;
    } while (upper != (uint16_t)(value >> 16) || upper != (uint16_t)(millis_cnt >> 16));
    return value;
}
#define SDCARD_DSPIC_MILLIS() sdcardSpi_boardMillis()
