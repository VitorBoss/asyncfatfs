#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef union {
    uint16_t value;
    struct {
        uint16_t SPIRBF : 1;
        uint16_t SPITBF : 1;
        uint16_t reservedLow : 4;
        uint16_t SPIROV : 1;
        uint16_t reservedHigh : 8;
        uint16_t SPIEN : 1;
    } bits;
} modelSpiStatus_t;

extern modelSpiStatus_t modelStatus;
extern uint16_t SPI3CON1;
extern uint16_t SPI3_flags;
extern uint16_t SPI3_data_size;
extern uint8_t *volatile SPI3_rx_ptr;
extern uint16_t modelInterruptEnabled;
extern uint16_t modelInterruptFlag;
extern bool modelSelected;
extern bool modelOtherBusy;
extern uint32_t modelTime;

#define SPI3STAT modelStatus.value
#define SPI3STATbits modelStatus.bits
#define _SPI3IE modelInterruptEnabled
#define _SPI3IF modelInterruptFlag
#define SDCARD_DSPIC_FCY_HZ 60000000UL
#define SDCARD_DSPIC_CS_INIT() (modelSelected = false)
#define SDCARD_DSPIC_CS(selected) (modelSelected = (selected))
#define SDCARD_DSPIC_OTHER_BUSY() modelOtherBusy
#define SDCARD_DSPIC_MILLIS() (modelTime / 1000)
#define SDCARD_DSPIC_MICROS() (++modelTime)
uint16_t modelRead(void);
void modelWrite(uint16_t value);
#define SDCARD_DSPIC_READ() modelRead()
#define SDCARD_DSPIC_WRITE(value) modelWrite(value)

void SPI3_set(uint16_t settings);
void SPI3_write(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored);
void SPI3_read(uint8_t *transmit, uint16_t count, uint8_t *receive, uint16_t ignored);
