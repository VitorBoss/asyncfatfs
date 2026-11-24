/*
 * Structure adapted from the supplied Cleanflight/Betaflight diskio.cpp.
 * GPL-3.0-or-later; see LICENSE.sdcard for the original notice.
 */
// SD SPI backend for AsyncFatFS. Transfers advance through sdcard_poll().
// Write callbacks retain buffer ownership until programming has finished.
#include <stddef.h>
#include <string.h>
#include "asyncfatfs_config.h"
#include "fat_standard.h"
#include "sdcard_impl.h"
#include "sdcard_spi_port.h"

#define CS_LOW() sdcardSpi_chipSelect(true)
#define CS_HIGH() sdcardSpi_chipSelect(false)
#define FCLK_SLOW() sdcardSpi_setClock(initializationClock)
#define FCLK_FAST() sdcardSpi_setClock(BENCH_SD_SPI_HZ)

#ifndef BENCH_SD_SPI_HZ
#define BENCH_SD_SPI_HZ 20000000UL
#endif
#if BENCH_SD_SPI_HZ <= 0 || BENCH_SD_SPI_HZ > 25000000UL
#error "SD default-speed SPI supports up to 25 MHz."
#endif

// SD SPI protocol constants; initialization must not exceed 400 kHz.
static const uint32_t initializationClock = 400000;
static const uint32_t initializationTimeout = 3000;
static const uint32_t readTimeout = 300;
static const uint32_t writeTimeout = 1000;
static const uint16_t transferChunk = 256; // Bound the synchronous work in one poll.
static const uint8_t responseBytes = 8;
static const uint8_t idleByte = 0xFF;
static const uint8_t idleResponse = 0x01;
static const uint8_t illegalCommand = 0x04;
static const uint8_t startBlock = 0xFE;
static const uint8_t startMultiWrite = 0xFC;
static const uint8_t stopMultiWrite = 0xFD;
static const uint8_t acceptedData = 0x05;
static const uint8_t dataResponseMask = 0x1F;
static const uint32_t interfacePattern = 0x1AB;
static const uint32_t highCapacityBit = 0x40000000UL;
static const uint32_t poweredUpBit = 0x80000000UL;

sdcard_t sdcard;

static inline uint32_t sdcard_commandAddress(uint32_t blockIndex)
{
    return sdcard.highCapacity ? blockIndex : blockIndex * FAT_SUPPORTED_SECTOR_SIZE;
}

static void sdcard_select(void)
{
    if (!sdcard.selected) {
        CS_LOW();
        sdcard.selected = true;
        xchg_spi(idleByte);
    }
}

static void sdcard_deselect(void)
{
    if (sdcard.selected) {
        CS_HIGH();
        xchg_spi(idleByte); // Eight clocks with CS high release MISO on the shared bus.
        sdcard.selected = false;
    }
}

static bool sdcard_waitForIdle(void)
{
    for (unsigned index = 0; index < responseBytes; index++) {
        if (xchg_spi(idleByte) == idleByte) {
            return true;
        }
    }
    return false;
}

// Seven-bit command CRC, polynomial x^7+x^3+1. Constant table in Flash.
static const uint8_t crc7Table[256] = {
    0x00, 0x09, 0x12, 0x1B, 0x24, 0x2D, 0x36, 0x3F, 0x48, 0x41, 0x5A, 0x53, 0x6C, 0x65, 0x7E, 0x77,
    0x19, 0x10, 0x0B, 0x02, 0x3D, 0x34, 0x2F, 0x26, 0x51, 0x58, 0x43, 0x4A, 0x75, 0x7C, 0x67, 0x6E,
    0x32, 0x3B, 0x20, 0x29, 0x16, 0x1F, 0x04, 0x0D, 0x7A, 0x73, 0x68, 0x61, 0x5E, 0x57, 0x4C, 0x45,
    0x2B, 0x22, 0x39, 0x30, 0x0F, 0x06, 0x1D, 0x14, 0x63, 0x6A, 0x71, 0x78, 0x47, 0x4E, 0x55, 0x5C,
    0x64, 0x6D, 0x76, 0x7F, 0x40, 0x49, 0x52, 0x5B, 0x2C, 0x25, 0x3E, 0x37, 0x08, 0x01, 0x1A, 0x13,
    0x7D, 0x74, 0x6F, 0x66, 0x59, 0x50, 0x4B, 0x42, 0x35, 0x3C, 0x27, 0x2E, 0x11, 0x18, 0x03, 0x0A,
    0x56, 0x5F, 0x44, 0x4D, 0x72, 0x7B, 0x60, 0x69, 0x1E, 0x17, 0x0C, 0x05, 0x3A, 0x33, 0x28, 0x21,
    0x4F, 0x46, 0x5D, 0x54, 0x6B, 0x62, 0x79, 0x70, 0x07, 0x0E, 0x15, 0x1C, 0x23, 0x2A, 0x31, 0x38,
    0x41, 0x48, 0x53, 0x5A, 0x65, 0x6C, 0x77, 0x7E, 0x09, 0x00, 0x1B, 0x12, 0x2D, 0x24, 0x3F, 0x36,
    0x58, 0x51, 0x4A, 0x43, 0x7C, 0x75, 0x6E, 0x67, 0x10, 0x19, 0x02, 0x0B, 0x34, 0x3D, 0x26, 0x2F,
    0x73, 0x7A, 0x61, 0x68, 0x57, 0x5E, 0x45, 0x4C, 0x3B, 0x32, 0x29, 0x20, 0x1F, 0x16, 0x0D, 0x04,
    0x6A, 0x63, 0x78, 0x71, 0x4E, 0x47, 0x5C, 0x55, 0x22, 0x2B, 0x30, 0x39, 0x06, 0x0F, 0x14, 0x1D,
    0x25, 0x2C, 0x37, 0x3E, 0x01, 0x08, 0x13, 0x1A, 0x6D, 0x64, 0x7F, 0x76, 0x49, 0x40, 0x5B, 0x52,
    0x3C, 0x35, 0x2E, 0x27, 0x18, 0x11, 0x0A, 0x03, 0x74, 0x7D, 0x66, 0x6F, 0x50, 0x59, 0x42, 0x4B,
    0x17, 0x1E, 0x05, 0x0C, 0x33, 0x3A, 0x21, 0x28, 0x5F, 0x56, 0x4D, 0x44, 0x7B, 0x72, 0x69, 0x60,
    0x0E, 0x07, 0x1C, 0x15, 0x2A, 0x23, 0x38, 0x31, 0x46, 0x4F, 0x54, 0x5D, 0x62, 0x6B, 0x70, 0x79
};

static uint8_t crc7(uint8_t checksum, uint8_t value)
{
    return crc7Table[(uint8_t)((checksum << 1) ^ value)];
}

static uint8_t sdcard_sendCommand(uint8_t code, uint32_t argument)
{
    sdcard_select();
    // CMD12 interrupts an active read stream; waiting for idle would consume data.
    if (code != SDCARD_COMMAND_GO_IDLE_STATE && code != SDCARD_COMMAND_STOP_TRANSMISSION && !sdcard_waitForIdle()) {
        return idleByte;
    }
    uint8_t packet[6] = {(uint8_t)(0x40 | code), (uint8_t)(argument >> 24),
        (uint8_t)(argument >> 16), (uint8_t)(argument >> 8), (uint8_t)(argument), 0};
    // CRC7 works for CMD0 and CMD8 (which require CRC even when CRC mode is off).
    uint8_t checksum = 0;
    for (unsigned index = 0; index < 5; index++) {
        checksum = crc7(checksum, packet[index]);
    }
    packet[5] = (uint8_t)((checksum << 1) | 1);
    xmit_spi_multi(packet, sizeof(packet));
    if (code == SDCARD_COMMAND_STOP_TRANSMISSION) {
        xchg_spi(idleByte); // CMD12 has one mandatory stuff byte before its R1b response.
    }
    for (unsigned index = 0; index < responseBytes; index++) {
        uint8_t response = xchg_spi(idleByte);
        if (!(response & 0x80)) {
            return response;
        }
    }
    return idleByte;
}

// CRC-CCITT/XMODEM (0x1021), no reflection and no final XOR. On STM32,
// this constant 512-byte lookup table lives in Flash, not writable SRAM.
static const uint16_t crc16Table[256] = {
    0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50A5, 0x60C6, 0x70E7,
    0x8108, 0x9129, 0xA14A, 0xB16B, 0xC18C, 0xD1AD, 0xE1CE, 0xF1EF,
    0x1231, 0x0210, 0x3273, 0x2252, 0x52B5, 0x4294, 0x72F7, 0x62D6,
    0x9339, 0x8318, 0xB37B, 0xA35A, 0xD3BD, 0xC39C, 0xF3FF, 0xE3DE,
    0x2462, 0x3443, 0x0420, 0x1401, 0x64E6, 0x74C7, 0x44A4, 0x5485,
    0xA56A, 0xB54B, 0x8528, 0x9509, 0xE5EE, 0xF5CF, 0xC5AC, 0xD58D,
    0x3653, 0x2672, 0x1611, 0x0630, 0x76D7, 0x66F6, 0x5695, 0x46B4,
    0xB75B, 0xA77A, 0x9719, 0x8738, 0xF7DF, 0xE7FE, 0xD79D, 0xC7BC,
    0x48C4, 0x58E5, 0x6886, 0x78A7, 0x0840, 0x1861, 0x2802, 0x3823,
    0xC9CC, 0xD9ED, 0xE98E, 0xF9AF, 0x8948, 0x9969, 0xA90A, 0xB92B,
    0x5AF5, 0x4AD4, 0x7AB7, 0x6A96, 0x1A71, 0x0A50, 0x3A33, 0x2A12,
    0xDBFD, 0xCBDC, 0xFBBF, 0xEB9E, 0x9B79, 0x8B58, 0xBB3B, 0xAB1A,
    0x6CA6, 0x7C87, 0x4CE4, 0x5CC5, 0x2C22, 0x3C03, 0x0C60, 0x1C41,
    0xEDAE, 0xFD8F, 0xCDEC, 0xDDCD, 0xAD2A, 0xBD0B, 0x8D68, 0x9D49,
    0x7E97, 0x6EB6, 0x5ED5, 0x4EF4, 0x3E13, 0x2E32, 0x1E51, 0x0E70,
    0xFF9F, 0xEFBE, 0xDFDD, 0xCFFC, 0xBF1B, 0xAF3A, 0x9F59, 0x8F78,
    0x9188, 0x81A9, 0xB1CA, 0xA1EB, 0xD10C, 0xC12D, 0xF14E, 0xE16F,
    0x1080, 0x00A1, 0x30C2, 0x20E3, 0x5004, 0x4025, 0x7046, 0x6067,
    0x83B9, 0x9398, 0xA3FB, 0xB3DA, 0xC33D, 0xD31C, 0xE37F, 0xF35E,
    0x02B1, 0x1290, 0x22F3, 0x32D2, 0x4235, 0x5214, 0x6277, 0x7256,
    0xB5EA, 0xA5CB, 0x95A8, 0x8589, 0xF56E, 0xE54F, 0xD52C, 0xC50D,
    0x34E2, 0x24C3, 0x14A0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
    0xA7DB, 0xB7FA, 0x8799, 0x97B8, 0xE75F, 0xF77E, 0xC71D, 0xD73C,
    0x26D3, 0x36F2, 0x0691, 0x16B0, 0x6657, 0x7676, 0x4615, 0x5634,
    0xD94C, 0xC96D, 0xF90E, 0xE92F, 0x99C8, 0x89E9, 0xB98A, 0xA9AB,
    0x5844, 0x4865, 0x7806, 0x6827, 0x18C0, 0x08E1, 0x3882, 0x28A3,
    0xCB7D, 0xDB5C, 0xEB3F, 0xFB1E, 0x8BF9, 0x9BD8, 0xABBB, 0xBB9A,
    0x4A75, 0x5A54, 0x6A37, 0x7A16, 0x0AF1, 0x1AD0, 0x2AB3, 0x3A92,
    0xFD2E, 0xED0F, 0xDD6C, 0xCD4D, 0xBDAA, 0xAD8B, 0x9DE8, 0x8DC9,
    0x7C26, 0x6C07, 0x5C64, 0x4C45, 0x3CA2, 0x2C83, 0x1CE0, 0x0CC1,
    0xEF1F, 0xFF3E, 0xCF5D, 0xDF7C, 0xAF9B, 0xBFBA, 0x8FD9, 0x9FF8,
    0x6E17, 0x7E36, 0x4E55, 0x5E74, 0x2E93, 0x3EB2, 0x0ED1, 0x1EF0
};

static uint16_t crc16(uint16_t checksum, uint8_t value)
{
    uint8_t index = (uint8_t)(checksum >> 8) ^ value;
    return (uint16_t)((checksum << 8) ^ crc16Table[index]);
}

// Both directions use the same chunk size, CRC and offset progression. Literal
// arguments at the two call sites let the optimizer specialize the SPI direction.
static inline bool sdcard_transferData(bool writing)
{
    uint16_t count = FAT_SUPPORTED_SECTOR_SIZE - sdcard.offset;
    if (count > transferChunk) {
        count = transferChunk;
    }
    uint8_t *buffer = sdcard.pendingOperation.buffer + sdcard.offset;
    // Null TX clocks 0xFF on STM32; null RX preserves the immutable write buffer.
    if (writing) {
        xmit_spi_multi(buffer, count);
    } else {
        rcvr_spi_multi(buffer, count);
    }
    for (uint16_t index = 0; index < count; index++) {
        sdcard.checksum = crc16(sdcard.checksum, buffer[index]);
    }
    sdcard.offset += count;
    return sdcard.offset == FAT_SUPPORTED_SECTOR_SIZE;
}

static bool sdcard_readStatusOkay(void)
{
    if (sdcard_sendCommand(SDCARD_COMMAND_SEND_STATUS, 0) != 0) {
        return false;
    }
    return xchg_spi(idleByte) == 0; // Second byte of the R2 status must also be clear.
}

static void sdcard_completeOperation(bool successful)
{
    if (sdcard.multiRead && (!successful || sdcard.multiReadBlocksRemain == 1)) {
        sdcard.readFailed = !successful;
        sdcard.state = SDCARD_STATE_STOP_READ_COMMAND;
        return; // Retain ownership until CMD12's busy period has ended.
    }
    sdcard_operationCompleteCallback_c callback = sdcard.pendingOperation.callback;
    uint8_t *buffer = sdcard.pendingOperation.buffer;
    uint32_t block = sdcard.pendingOperation.blockIndex;
    uint32_t callbackData = sdcard.pendingOperation.callbackData;
    sdcardBlockOperation_e operation = sdcard.writing ? SDCARD_BLOCK_OPERATION_WRITE : SDCARD_BLOCK_OPERATION_READ;
    sdcard.pendingOperation.callback = NULL;
    sdcard.pendingOperation.buffer = NULL;
    if (!successful) {
        sdcard.state = SDCARD_STATE_NOT_PRESENT;
        sdcard.multiReadBlocksRemain = 0;
        sdcard.multiWriteBlocksRemain = 0;
        sdcard.multiWrite = false;
        sdcard_deselect();
    } else if (sdcard.writing) {
        sdcard.writes++;
        if (sdcard.multiWrite) {
            sdcard.multiWriteNextBlock++;
            sdcard.multiWriteBlocksRemain--;
            sdcard.state = sdcard.multiWriteBlocksRemain ? SDCARD_STATE_READY : SDCARD_STATE_STOP_WRITE_TOKEN;
        } else {
            sdcard.state = SDCARD_STATE_READY;
            sdcard_deselect();
        }
    } else {
        sdcard.reads++;
        if (sdcard.multiReadBlocksRemain) {
            sdcard.multiReadNextBlock++;
            sdcard.multiReadBlocksRemain--;
        }
        sdcard.state = SDCARD_STATE_READY;
        if (!sdcard.multiRead) {
            sdcard_deselect();
        }
    }
    if (callback) {
        callback(operation, block, successful ? buffer : NULL, callbackData);
    }
}

static bool sdcard_timedOut(uint32_t limit)
{
    return (uint32_t)(sdcardSpi_millis() - sdcard.operationStartTime) >= limit;
}

static bool sdcard_fetchCSD(void);
static void sdcard_failInitialization(void);

static bool sdcardSpi_poll(void)
{
    uint8_t response;
    if (sdcard.state == SDCARD_STATE_NOT_PRESENT ||
        (!sdcard.initialized && sdcard.state >= SDCARD_STATE_READY)) {
        return false;
    }
    // Initialization and I/O share the original central state machine.
    // Each state performs bounded SPI work and returns while waiting.
    doMore:
    switch (sdcard.state) {
        case SDCARD_STATE_RESET:
            for (unsigned index = 0; index < 10; index++) {
                xchg_spi(idleByte); // At least 74 clocks with CS high enter SPI mode.
            }
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard.state = SDCARD_STATE_CARD_SET_IDLE;
            break;
        case SDCARD_STATE_CARD_SET_IDLE:
            response = sdcard_sendCommand(SDCARD_COMMAND_GO_IDLE_STATE, 0);
            sdcard_deselect();
            if (response == idleResponse) {
                sdcard.state = SDCARD_STATE_VALIDATE_INTERFACE;
                goto doMore;
            } else if (sdcard_timedOut(initializationTimeout)) {
                sdcard_failInitialization();
            }
            break;
        case SDCARD_STATE_VALIDATE_INTERFACE:
            response = sdcard_sendCommand(SDCARD_COMMAND_SEND_IF_COND, interfacePattern);
            if (response == idleResponse) {
                uint32_t echoed = 0;
                for (unsigned index = 0; index < 4; index++) {
                    echoed = (echoed << 8) | xchg_spi(idleByte);
                }
                sdcard.versionTwo = echoed == interfacePattern;
                if (!sdcard.versionTwo) {
                    sdcard_failInitialization();
                    break;
                }
            } else if (response != (idleResponse | illegalCommand)) {
                sdcard_failInitialization();
                break;
            }
            sdcard_deselect();
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard.state = SDCARD_STATE_CARD_INIT_APP_PREFIX;
            goto doMore;
            break;
        case SDCARD_STATE_CARD_INIT_APP_PREFIX:
            if (sdcard_timedOut(initializationTimeout)) {
                sdcard_failInitialization();
                break;
            }
            response = sdcard_sendCommand(SDCARD_COMMAND_APP_CMD, 0);
            sdcard_deselect();
            if (response == idleResponse || response == 0) {
                sdcard.state = SDCARD_STATE_CARD_INIT_IN_PROGRESS;
                goto doMore;
            } else {
                sdcard_failInitialization();
            }
            break;
        case SDCARD_STATE_CARD_INIT_IN_PROGRESS:
            if (sdcard_timedOut(initializationTimeout)) {
                sdcard_failInitialization();
                break;
            }
            response = sdcard_sendCommand(SDCARD_ACOMMAND_SEND_OP_COND, sdcard.versionTwo ? highCapacityBit : 0);
            sdcard_deselect();
            if (response == 0) {
                sdcard.state = SDCARD_STATE_INITIALIZATION_READ_OCR;
            } else if (response == idleResponse) {
                sdcard.state = SDCARD_STATE_CARD_INIT_APP_PREFIX;
            } else {
                sdcard_failInitialization();
            }
            break;
        case SDCARD_STATE_INITIALIZATION_READ_OCR: {
            if (sdcard_sendCommand(SDCARD_COMMAND_READ_OCR, 0)) {
                sdcard_failInitialization();
                break;
            }
            uint32_t ocr = 0;
            for (unsigned index = 0; index < 4; index++) {
                ocr = (ocr << 8) | xchg_spi(idleByte);
            }
            sdcard_deselect();
            if (!(ocr & poweredUpBit) || !(ocr & 0x00300000UL)) {
                sdcard_failInitialization();
                break;
            }
            sdcard.highCapacity = sdcard.versionTwo && (ocr & highCapacityBit);
            sdcard.state = sdcard.highCapacity ? SDCARD_STATE_INITIALIZATION_SEND_CSD
                                                : SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH;
            break;
        }
        case SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH:
            if (sdcard_sendCommand(SDCARD_COMMAND_SET_BLOCKLEN, FAT_SUPPORTED_SECTOR_SIZE)) {
                sdcard_failInitialization();
                break;
            }
            sdcard_deselect();
            sdcard.state = SDCARD_STATE_INITIALIZATION_SEND_CSD;
            break;
        case SDCARD_STATE_INITIALIZATION_SEND_CSD:
            if (sdcard_sendCommand(SDCARD_COMMAND_SEND_CSD, 0)) {
                sdcard_failInitialization();
                break;
            }
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard.state = SDCARD_STATE_INITIALIZATION_CSD_TOKEN;
            break;
        case SDCARD_STATE_INITIALIZATION_CSD_TOKEN:
            for (unsigned index = 0; index < responseBytes; index++) {
                uint8_t token = xchg_spi(idleByte);
                if (token == startBlock) {
                    sdcard.state = SDCARD_STATE_INITIALIZATION_RECEIVE_CSD;
                    break;
                }
                if (token != idleByte) {
                    sdcard_failInitialization();
                    break;
                }
            }
            if (sdcard.state == SDCARD_STATE_INITIALIZATION_CSD_TOKEN && sdcard_timedOut(readTimeout)) {
                sdcard_failInitialization();
            }
            goto doMore;
            break;
        case SDCARD_STATE_INITIALIZATION_RECEIVE_CSD:
            if (!sdcard_fetchCSD()) {
                sdcard_failInitialization();
                break;
            }
            sdcard_deselect();
            FCLK_FAST();
            sdcard.initialized = true;
            sdcard.state = SDCARD_STATE_READY;
            return true;
            break;
        case SDCARD_STATE_READY:
            return true;
        case SDCARD_STATE_READ_COMMAND:
            if (sdcard_sendCommand(sdcard.multiReadBlocksRemain > 1 ? SDCARD_COMMAND_READ_MULTIPLE_BLOCK : SDCARD_COMMAND_READ_SINGLE_BLOCK,
                    sdcard_commandAddress(sdcard.pendingOperation.blockIndex))) {
                sdcard_completeOperation(false);
                break;
            }
            sdcard.multiRead = sdcard.multiReadBlocksRemain > 1;
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard.state = SDCARD_STATE_READING;
            goto doMore;
            break;
        case SDCARD_STATE_STOP_READ_COMMAND:
            if (sdcard_sendCommand(SDCARD_COMMAND_STOP_TRANSMISSION, 0)) {
                sdcard.multiRead = false;
                sdcard_completeOperation(false);
            } else {
                sdcard.operationStartTime = sdcardSpi_millis();
                sdcard.state = SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ;
            }
            break;
        case SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ:
            if (sdcard_waitForIdle()) {
                sdcard.multiRead = false;
                if (sdcard.pendingOperation.buffer) {
                    sdcard_completeOperation(!sdcard.readFailed);
                } else {
                    sdcard.state = SDCARD_STATE_READY;
                    sdcard_deselect();
                }
            } else if (sdcard_timedOut(readTimeout)) {
                sdcard.multiRead = false;
                sdcard_completeOperation(false);
            }
            break;
        case SDCARD_STATE_READING:
            for (unsigned index = 0; index < responseBytes; index++) {
                uint8_t token = xchg_spi(idleByte);
                if (token == startBlock) {
                    sdcard.state = SDCARD_STATE_RECEIVING_READ;
                    goto doMore;
                }
                if (token != idleByte) {
                    sdcard_completeOperation(false);
                    break;
                }
            }
            if (sdcard.state == SDCARD_STATE_READING && sdcard_timedOut(readTimeout)) {
                sdcard_completeOperation(false);
            }
            break;
        case SDCARD_STATE_RECEIVING_READ:
            if (sdcard_transferData(false)) {
                uint16_t received = (uint16_t)(xchg_spi(idleByte)) << 8;
                received |= xchg_spi(idleByte);
                sdcard_completeOperation(received == sdcard.checksum);
            }
            break;
        case SDCARD_STATE_WRITE_COMMAND:
            if (sdcard_sendCommand(SDCARD_COMMAND_WRITE_BLOCK, sdcard_commandAddress(sdcard.pendingOperation.blockIndex))) {
                sdcard_completeOperation(false);
                break;
            }
            sdcard.state = SDCARD_STATE_SENDING_WRITE;
            goto doMore;
            break;
        case SDCARD_STATE_SENDING_WRITE:
            if (!sdcard.offset) {
                xchg_spi(idleByte);
                xchg_spi(sdcard.multiWrite ? startMultiWrite : startBlock);
            }
            if (sdcard_transferData(true)) {
                xchg_spi((uint8_t)(sdcard.checksum >> 8));
                xchg_spi((uint8_t)(sdcard.checksum));
                sdcard.operationStartTime = sdcardSpi_millis();
                sdcard.state = SDCARD_STATE_WRITE_RESPONSE;
                goto doMore;
            }
            break;
        case SDCARD_STATE_WRITE_RESPONSE:
            for (unsigned index = 0; index < responseBytes; index++) {
                uint8_t response = xchg_spi(idleByte);
                if (response == idleByte) {
                    continue;
                }
                if ((response & dataResponseMask) == acceptedData) {
                    xchg_spi(idleByte); // Allow the card's one-byte busy-assertion delay.
                    sdcard.operationStartTime = sdcardSpi_millis();
                    sdcard.state = SDCARD_STATE_WAITING_FOR_WRITE;
                    goto doMore;
                } else {
                    sdcard_completeOperation(false);
                }
                break;
            }
            if (sdcard.state == SDCARD_STATE_WRITE_RESPONSE && sdcard_timedOut(writeTimeout)) {
                sdcard_completeOperation(false);
            }
            break;
        case SDCARD_STATE_WAITING_FOR_WRITE:
            if (sdcard_waitForIdle()) {
                sdcard_completeOperation(sdcard.multiWrite || sdcard_readStatusOkay());
            } else if (sdcard_timedOut(writeTimeout)) {
                sdcard_completeOperation(false);
            }
            break;
        case SDCARD_STATE_STOP_WRITE_TOKEN:
            xchg_spi(idleByte);
            xchg_spi(stopMultiWrite);
            xchg_spi(idleByte); // N_BR: busy may start one byte after the stop token.
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard.state = SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE;
            goto doMore;
            break;
        case SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE:
            if (sdcard_waitForIdle()) {
                bool successful = sdcard_readStatusOkay();
                sdcard.multiWrite = false;
                sdcard.multiWriteBlocksRemain = 0;
                sdcard.state = successful ? SDCARD_STATE_READY : SDCARD_STATE_NOT_PRESENT;
                sdcard_deselect();
            } else if (sdcard_timedOut(writeTimeout)) {
                sdcard_completeOperation(false);
            }
            break;
        case SDCARD_STATE_NOT_PRESENT:
            break;
        default:
            break;
    }
    return sdcard.state == SDCARD_STATE_READY;
}

sdcardOperationStatus_e sdcard_endWriteBlocks(void)
{
    if (!sdcard.initialized || sdcard.state == SDCARD_STATE_NOT_PRESENT) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    if (sdcard.multiWrite) {
        sdcard.state = SDCARD_STATE_STOP_WRITE_TOKEN;
        return SDCARD_OPERATION_IN_PROGRESS;
    }
    return SDCARD_OPERATION_SUCCESS;
}

static inline void sdcard_drainOperation(void)
{
    while (sdcard.initialized && sdcard.state != SDCARD_STATE_READY && sdcard.state != SDCARD_STATE_NOT_PRESENT) {
        sdcard_poll();
    }
}

void sdcard_reset(void)
{
    // Cancel software ownership first. No callback from the retired session may run.
    sdcard.pendingOperation.callback = NULL;
    if (!sdcard.initialized) {
        sdcard.state = SDCARD_STATE_NOT_PRESENT;
        sdcard_deselect();
        return; // Cancel initialization without advancing its state machine.
    }
    if (sdcard.state == SDCARD_STATE_READ_COMMAND || sdcard.state == SDCARD_STATE_WRITE_COMMAND ||
        (sdcard.state == SDCARD_STATE_SENDING_WRITE && !sdcard.offset && sdcard.multiWrite)) {
        sdcard.pendingOperation.buffer = NULL;
        sdcard.state = SDCARD_STATE_READY;
        if (!sdcard.multiWrite) {
            sdcard_deselect();
        }
    }
    // Already-started transfers must release their buffer/card before returning.
    sdcard_drainOperation();
    if (sdcard.initialized && sdcard.multiWrite) {
        sdcard_endWriteBlocks();
        sdcard_drainOperation();
    }
    sdcard.pendingOperation.buffer = NULL;
    if (sdcard.initialized && sdcard.multiRead && sdcard.state == SDCARD_STATE_READY) {
        sdcard_endReadBlocks();
        sdcard_drainOperation();
    }
    sdcard.multiReadBlocksRemain = 0;
    sdcard_deselect();
}

static bool sdcard_validRange(uint32_t first, uint32_t count)
{
    return sdcard.initialized && sdcard.state != SDCARD_STATE_NOT_PRESENT && count && first < sdcard.numBlocks &&
        count <= sdcard.numBlocks - first;
}

// An idle state between sectors can still own a CMD18/CMD25 stream. Stop a
// conflicting stream and let the caller retry after poll has completed its stop.
static inline bool sdcard_prepareSession(bool writing, uint32_t blockIndex)
{
    if (sdcard.multiWrite && (!writing || blockIndex != sdcard.multiWriteNextBlock)) {
        sdcard_endWriteBlocks();
        return false;
    }
    if (sdcard.multiRead && (writing || blockIndex != sdcard.multiReadNextBlock)) {
        sdcard_endReadBlocks();
        return false;
    }
    return true;
}

static void sdcard_queueOperation(
    uint32_t block, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t callbackData, bool writing)
{
    sdcard.pendingOperation.blockIndex = block;
    sdcard.pendingOperation.buffer = buffer;
    sdcard.pendingOperation.callback = callback;
    sdcard.pendingOperation.callbackData = callbackData;
    sdcard.offset = 0;
    sdcard.checksum = 0;
    sdcard.writing = writing;
    sdcard.state = writing ? (sdcard.multiWrite ? SDCARD_STATE_SENDING_WRITE : SDCARD_STATE_WRITE_COMMAND)
                            : (sdcard.multiRead ? SDCARD_STATE_READING : SDCARD_STATE_READ_COMMAND);
    if (!writing && sdcard.multiRead) {
        sdcard.operationStartTime = sdcardSpi_millis();
    }
    sdcardSpi_poll(); //Start now
}

static bool sdcardSpi_readBlock(
    uint32_t blockIndex, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    if (!buffer || !sdcard_validRange(blockIndex, 1) || sdcard.state != SDCARD_STATE_READY) {
        return false;
    }
    if (!sdcard_prepareSession(false, blockIndex)) {
        return false;
    }
    if (sdcard.multiReadBlocksRemain && blockIndex != sdcard.multiReadNextBlock) {
        sdcard.multiReadBlocksRemain = 0;
    }
    sdcard_queueOperation(blockIndex, buffer, callback, callbackData, false);
    return true;
}

static sdcardOperationStatus_e sdcardSpi_writeBlock(
    uint32_t blockIndex, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    if (!buffer || !sdcard_validRange(blockIndex, 1)) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!sdcard_prepareSession(true, blockIndex)) {
        return SDCARD_OPERATION_BUSY;
    }
    sdcard.multiReadBlocksRemain = 0;
    sdcard_queueOperation(blockIndex, buffer, callback, callbackData, true);
    return SDCARD_OPERATION_IN_PROGRESS;
}

static sdcardOperationStatus_e sdcardSpi_beginWriteBlocks(uint32_t blockIndex, uint32_t blockCount)
{
    if (!sdcard_validRange(blockIndex, blockCount)) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!sdcard_prepareSession(true, blockIndex)) {
        return SDCARD_OPERATION_BUSY;
    }
    if (sdcard.multiWrite) {
        return SDCARD_OPERATION_SUCCESS;
    }
    sdcard.multiReadBlocksRemain = 0;
    // Do not send speculative ACMD23/pre-erase for metadata sectors.
    if (sdcard_sendCommand(SDCARD_COMMAND_WRITE_MULTIPLE_BLOCK, sdcard_commandAddress(blockIndex))) {
        sdcard_completeOperation(false);
        return SDCARD_OPERATION_FAILURE;
    }
    sdcard.multiWriteNextBlock = blockIndex;
    sdcard.multiWriteBlocksRemain = blockCount;
    sdcard.multiWrite = true;
    return SDCARD_OPERATION_SUCCESS;
}

sdcardOperationStatus_e sdcard_beginReadBlocks(uint32_t blockIndex, uint32_t blockCount)
{
    if (!sdcard_validRange(blockIndex, blockCount)) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!sdcard_prepareSession(false, blockIndex)) {
        return SDCARD_OPERATION_BUSY;
    }
    // CMD18 is issued lazily with the first buffer; no extra sector buffer is needed.
    if (!sdcard.multiReadBlocksRemain || sdcard.multiReadNextBlock != blockIndex) {
        sdcard.multiReadNextBlock = blockIndex;
        sdcard.multiReadBlocksRemain = blockCount;
    }
    return SDCARD_OPERATION_SUCCESS;
}

sdcardOperationStatus_e sdcard_endReadBlocks(void)
{
    if (!sdcard.initialized || sdcard.state == SDCARD_STATE_NOT_PRESENT) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    sdcard.multiReadBlocksRemain = 0;
    if (sdcard.multiRead) {
        sdcard.readFailed = false;
        sdcard.state = SDCARD_STATE_STOP_READ_COMMAND;
        return SDCARD_OPERATION_IN_PROGRESS;
    }
    return SDCARD_OPERATION_SUCCESS;
}

bool sdcard_isReadBlockInSequence(uint32_t blockIndex)
{
    return sdcard.initialized && sdcard.state == SDCARD_STATE_READY && !sdcard.multiWrite && sdcard.multiReadBlocksRemain &&
        sdcard.multiReadNextBlock == blockIndex;
}

static bool sdcard_fetchCSD(void)
{
    // The sdcard_sendCommand/token states already accepted this CSD. Only 16 data bytes
    // and their CRC are transferred here; no wait loop or persistent buffer.
    uint8_t csd[SDCARD_CSD_REGISTER_BYTES];
    uint16_t checksum = 0;
    for (unsigned index = 0; index < sizeof(csd); index++) {
        csd[index] = xchg_spi(idleByte);
        checksum = crc16(checksum, csd[index]);
    }
    uint16_t received = (uint16_t)(xchg_spi(idleByte)) << 8;
    received |= xchg_spi(idleByte);
    if (checksum != received || !(csd[15] & 1)) {
        return false;
    }
    uint64_t sectors;
    if ((csd[0] >> 6) == 1 && sdcard.highCapacity) {
        uint32_t size = ((uint32_t)(csd[7] & 0x3F) << 16) | ((uint32_t)(csd[8]) << 8) | csd[9];
        sectors = ((uint64_t)(size) + 1) * 1024;
    } else if ((csd[0] >> 6) == 0 && !sdcard.highCapacity) {
        uint32_t size =
            ((uint32_t)(csd[6] & 3) << 10) | ((uint32_t)(csd[7]) << 2) | (csd[8] >> 6);
        unsigned multiplier = ((csd[9] & 3) << 1) | (csd[10] >> 7);
        uint64_t bytes = ((uint64_t)(size) + 1) << (multiplier + 2 + (csd[5] & 0x0F));
        if (bytes > UINT32_MAX) {
            return false; // SDSC sdcard_sendCommand byte addresses must fit uint32_t.
        }
        sectors = bytes / FAT_SUPPORTED_SECTOR_SIZE;
    } else {
        return false;
    }
    if (!sectors || sectors > UINT32_MAX) {
        return false;
    }
    sdcard.numBlocks = (uint32_t)(sectors);
    return true;
}

static void sdcard_failInitialization(void)
{
    sdcard_deselect();
    sdcardSpi_portEnd();
    sdcard.state = SDCARD_STATE_NOT_PRESENT;
}


bool sdcardSpi_init(void)
{
    // Start only. sdcard_poll() owns initialization and reports readiness later.
    if (sdcard.initialized ||
        (sdcard.state > SDCARD_STATE_NOT_PRESENT && sdcard.state < SDCARD_STATE_READY)) {
        return false;
    }
    memset(&sdcard, 0, sizeof(sdcard));
    sdcardSpi_portInit();
    // Dedicated bus: selection never reconfigures SPI or ends the transaction.
    FCLK_SLOW();
    sdcard.state = SDCARD_STATE_RESET;
    return true;
}

bool sdcard_isInitialized(void)
{
    return sdcard.initialized && sdcard.state != SDCARD_STATE_NOT_PRESENT;
}

#ifdef AFATFS_DEBUG
bool sdcard_isWaitingForCard(void)
{
    return sdcard.initialized && (sdcard.state == SDCARD_STATE_READING ||
        sdcard.state == SDCARD_STATE_WRITE_RESPONSE || sdcard.state == SDCARD_STATE_WAITING_FOR_WRITE ||
        sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ ||
        sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE);
}

#endif

void sdcardSpi_shutdown(void)
{
    sdcard_reset();
    sdcardSpi_portEnd();
    sdcard.initialized = false;
}

bool sdcard_isFunctional(void)
{
    return sdcard.state != SDCARD_STATE_NOT_PRESENT;
}

uint32_t sdcard_getBlockCount(void)
{
    return sdcard.numBlocks;
}

uint32_t sdcard_getReadCount(void)
{
    return sdcard.reads;
}

uint32_t sdcard_getWriteCount(void)
{
    return sdcard.writes;
}

bool sdcard_readBlock(uint32_t blockIndex, uint8_t *buffer,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return sdcardSpi_readBlock(blockIndex, buffer, callback, callbackData);
}

sdcardOperationStatus_e sdcard_beginWriteBlocks(uint32_t blockIndex, uint32_t blockCount)
{
    return sdcardSpi_beginWriteBlocks(blockIndex, blockCount);
}

sdcardOperationStatus_e sdcard_writeBlock(uint32_t blockIndex, uint8_t *buffer,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return sdcardSpi_writeBlock(blockIndex, buffer, callback, callbackData);
}

bool sdcard_poll(void)
{
    return sdcardSpi_poll();
}

#ifdef SDCARD_PROFILING
static void sdcardSpi_setProfilerCallback(sdcard_profilerCallback_c callback)
{
    sdcard.profiler = callback;
}
#endif
