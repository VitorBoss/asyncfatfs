// STM32duino's C SPI API, also used internally by SPIClass. No C++ is required.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "wiring.h"
#include "pins_arduino.h"
#include "spi_com.h"
#include "sdcard_spi_port.h"

static spi_t SD_SPI;

void sdcardSpi_portInit(void)
{
    memset(&SD_SPI, 0, sizeof(SD_SPI));
    SD_SPI.pin_mosi = digitalPinToPinName(PB15);
    SD_SPI.pin_miso = digitalPinToPinName(PB14);
    SD_SPI.pin_sclk = digitalPinToPinName(PC7);
    SD_SPI.pin_ssel = NC;
#if !defined(USE_HALV2_DRIVER)
    SD_SPI.handle.State = HAL_SPI_STATE_RESET;
#endif
    pinMode(PC6, OUTPUT);
    digitalWrite(PC6, HIGH);
}

void sdcardSpi_portEnd(void)
{
    if (SD_SPI.spi != NULL) {
        spi_deinit(&SD_SPI);
    }
}

void sdcardSpi_setClock(uint32_t frequency)
{
    // Dedicated bus: called once at 400 kHz and once at the operational clock.
    spi_init(&SD_SPI, frequency, SPI_MODE0_C, true, SPI_CONTROLLER_C);
}

void sdcardSpi_chipSelect(bool selected)
{
    digitalWrite(PC6, selected ? LOW : HIGH);
}

uint32_t sdcardSpi_millis(void)
{
    return millis();
}

uint8_t xchg_spi(uint8_t value)
{
    spi_transfer(&SD_SPI, &value, &value, 1);
    return value;
}

void xmit_spi_multi(const uint8_t *buffer, uint16_t count)
{
    spi_transfer(&SD_SPI, buffer, NULL, count);
}

void rcvr_spi_multi(uint8_t *buffer, uint16_t count)
{
    // STM32 clocks 0xFF for null TX; no dummy buffer or memset is necessary.
    spi_transfer(&SD_SPI, NULL, buffer, count);
}
