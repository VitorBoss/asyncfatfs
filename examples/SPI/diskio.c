/*
 * Adapted directly from RM-ECU-Assembly standalone/sdCard/asyncfatfs/diskio.c.
 * Original function order retained; protocol continuations are all in this file.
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
#define FCLK_SLOW() sdcardSpi_setClock(SDCARD_MAX_SPI_INIT_CLK_HZ)
#define FCLK_FAST() sdcardSpi_setClock(BENCH_SD_SPI_HZ)

#ifndef BENCH_SD_SPI_HZ
#define BENCH_SD_SPI_HZ 20000000UL
#endif
#if BENCH_SD_SPI_HZ <= 0 || BENCH_SD_SPI_HZ > 25000000UL
#error "SD default-speed SPI supports up to 25 MHz."
#endif

// SD SPI protocol constants; initialization must not exceed 400 kHz.
// Retain the original dsPIC names and values for the shared protocol limits.
#define SDCARD_MAX_SPI_INIT_CLK_HZ 400000UL
#define SDCARD_INIT_NUM_DUMMY_BYTES 10
#define SDCARD_MAXIMUM_BYTE_DELAY_FOR_CMD_REPLY 8
// Bound CRC/normalization work per poll; payload SPI remains asynchronous.
#define SDCARD_NON_DMA_CHUNK_SIZE 256
// CMD8: supported voltage range plus the original echo/check pattern.
#define SDCARD_IF_COND_CHECK_PATTERN 0xAB
#define SDCARD_IF_COND_ARGUMENT (0x100UL | SDCARD_IF_COND_CHECK_PATTERN)
#define SDCARD_INITIALIZATION_COMMAND_CRC 0x95
#if SDCARD_IF_COND_ARGUMENT != 0x1AB
#error "The fixed CMD8 CRC requires argument 0x1AB."
#endif
static const uint32_t initializationTimeout = 3000;
static const uint32_t readTimeout = 300;
static const uint32_t writeTimeout = 1000;
#if FAT_SUPPORTED_SECTOR_SIZE != SDCARD_BLOCK_SIZE
#error "SD and filesystem sector sizes must match."
#endif
static const uint8_t idleByte = 0xFF;
static const uint8_t idleResponse = 0x01;
static const uint8_t illegalCommand = 0x04;
static const uint8_t startBlock = 0xFE;
static const uint8_t startMultiWrite = 0xFC;
static const uint8_t stopMultiWrite = 0xFD;
static const uint8_t acceptedData = 0x05;
static const uint8_t dataResponseMask = 0x1F;
static const uint32_t highCapacityBit = 0x40000000UL;
static const uint32_t poweredUpBit = 0x80000000UL;

sdcard_t sdcard;
typedef char sdcardStartupScratchFits[
    sizeof(sdcard.pendingOperation) >= SDCARD_INIT_NUM_DUMMY_BYTES ? 1 : -1];
// Initialization can borrow the pending-operation prefix and the not-yet-known
// capacity. This also fits 16-bit pointers, without adding a CSD buffer.
typedef char sdcardCsdScratchFits[
    offsetof(sdcard_t, numBlocks) + sizeof(sdcard.numBlocks) >= SDCARD_CSD_REGISTER_BYTES ? 1 : -1];

#include "diskio_trace.inc"


// Receive status values from the dsPIC driver; no extra global rcvStat storage.
typedef enum {
    SDCARD_RECEIVE_SUCCESS,
    SDCARD_RECEIVE_BLOCK_WAITING,
    SDCARD_RECEIVE_BLOCK_IN_PROGRESS,
    SDCARD_RECEIVE_ERROR
} sdcardReceiveBlockStatus_e;

#if SDCARD_USE_DATA_CRC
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
#endif

static void sdcard_select(void);
static void sdcard_deselect(void);
static void sdcard_completeOperation(bool successful);
static bool sdcard_timedOut(uint32_t limit);
static void sdcard_failInitialization(void);
static bool sdcardSpi_poll(void);
static inline void sdcard_drainOperation(void);
static bool sdcard_validRange(uint32_t first, uint32_t count);
static inline bool sdcard_prepareSession(bool writing, uint32_t blockIndex);
static void sdcard_queueOperation(
    uint32_t block, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t callbackData, bool writing);
static int sdcard_sendCommand(uint8_t code, uint32_t argument);
static bool sdcard_asyncTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count, bool payload);
static uint8_t sdcard_controlByte(uint8_t value);
static void sdcard_asyncState(sdcardState_e state);
static bool sdcard_asyncData(bool writing);
static int sdcard_asyncWriteStatus(void);
static void sdcard_asyncFail(void);
static bool sdcard_parseCSD(const uint8_t *csd);


/*-----------------------------------------------------------------------*/
/* SPI Transactions (Platform dependent)                                 */
/*-----------------------------------------------------------------------*/
/* Single byte SPI transaction */
/* xchg_spi is the synchronous one-byte primitive supplied by the board port. */
static uint8_t sdcard_controlByte(uint8_t value)
{
#ifdef AFATFS_DEBUG
    uint32_t started = sdcard_traceActive() ? sdcardSpi_micros() : 0;
#endif
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    work->byte = xchg_spi(value);
#ifdef AFATFS_DEBUG
    if (sdcard_traceActive()) {
        sdcard_traceSpi(started, 1, false);
    }
#endif
    return work->byte;
}

/* Submit a buffer, then observe its IRQ completion on subsequent polls. */
static bool sdcard_asyncTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count, bool payload)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    if (!work->pending) {
        work->pending = true;
        if (!sdcardSpi_startTransfer(transmit, receive, count)) {
            work->failed = true;
        }
        return false;
    }
    int status = sdcardSpi_transferStatus();
    if (!status) {
        return false;
    }
    work->pending = false;
    if (status < 0) {
        work->failed = true;
        return false;
    }
#ifdef AFATFS_DEBUG
    if (sdcard_traceActive() && status > 0) {
        sdcard_traceSpi(sdcardSpi_micros() - sdcardSpi_transferElapsed(), count, payload);
    }
#else
    (void)payload;
#endif
    return true;
}

/**
 * Returns true if the card has already been, or is currently, initializing and hasn't encountered enough errors to
 * trip our error threshold and be disabled (i.e. our card is in and working!)
 */
static bool sdcardSpi_isFunctional(void)
{
    return sdcard.state != SDCARD_STATE_NOT_PRESENT;
}

static void sdcard_select(void)
{
    if (!sdcard.selected) {
        CS_LOW();
        sdcard.selected = true;
    }
}

static void sdcard_deselect(void)
{
    if (sdcard.selected) {
        CS_HIGH();
        sdcardSpi_workspace()->release = true;
        sdcard.selected = false;
    }
}

static void sdcard_asyncState(sdcardState_e state)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    work->phase = 0;
    work->index = 0;
    work->normalizeWithCrc = false;
    sdcard.state = state;
}

/**
 * Cancel the current session and retire its buffers without a callback from
 * the cancelled operation. Started transfers finish before ownership is released.
 */
void sdcard_reset(void)
{
#ifdef AFATFS_DEBUG
    sdcard_readStopReason(SDCARD_READ_STOP_RESET);
    sdcard_traceStopReason(SDCARD_WRITE_STOP_RESET);
#endif
    // Cancel software ownership first. No callback from the retired session may run.
    sdcard.pendingOperation.callback = NULL;
    if (!sdcard.initialized) {
        sdcardSpi_abortTransfer();
        memset(sdcardSpi_workspace(), 0, sizeof(sdcardSpiWorkspace_t));
        memset(&sdcard.pendingOperation, 0, sizeof(sdcard.pendingOperation));
        sdcard.numBlocks = 0;
        sdcard.state = SDCARD_STATE_NOT_PRESENT;
        sdcard_deselect();
        return; // Cancel initialization without advancing its state machine.
    }
    if (!sdcard.selected && !sdcardSpi_workspace()->pending &&
        (sdcard.state == SDCARD_STATE_READ_COMMAND || sdcard.state == SDCARD_STATE_WRITE_COMMAND ||
            sdcard.state == SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE)) {
        // A command deferred for bus ownership has not touched the card.
        // Cancel it without draining polls against another device's CS.
        sdcard.pendingOperation.buffer = NULL;
        sdcard.state = SDCARD_STATE_READY;
        sdcard.operationStarted = false;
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

static void sdcard_completeOperation(bool successful)
{
#ifdef AFATFS_DEBUG
    if (!successful) {
        sdcardSpi_captureFailure(sdcard.state);
    }
    sdcard_traceWaitEnd();
    if (sdcardWriteStudy.active && sdcard.writing && sdcard.pendingOperation.buffer) {
        if (!successful) {
            sdcardWriteStudy.trace.failedBlocks++;
        } else if (sdcard.multiWrite) {
            sdcardWriteStudy.trace.cmd25ConfirmedBlocks++;
            if (sdcardWriteStudy.sessionOpen) {
                sdcardWriteStudy.current.confirmedBlocks++;
            }
        } else {
            sdcardWriteStudy.trace.cmd24ConfirmedBlocks++;
        }
    }
    if (!successful) {
        sdcard_traceSessionEnd(SDCARD_WRITE_SESSION_ABORTED);
    }
#endif
    if (sdcard.multiRead && (!successful || sdcard.multiReadBlocksRemain == 1)) {
#ifdef AFATFS_DEBUG
        sdcard_readStopReason(successful ? SDCARD_READ_STOP_HINT_END : SDCARD_READ_STOP_IO_ERROR);
#endif
        sdcard.readFailed = !successful;
        sdcard.state = SDCARD_STATE_STOP_READ_COMMAND;
        sdcard.operationStarted = false;
        return; // Retain ownership until CMD12's busy period has ended.
    }
#ifdef AFATFS_DEBUG
    sdcard_readCompleted(successful);
#endif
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
            if (sdcard.multiWriteBlocksRemain) {
                sdcard.multiWriteBlocksRemain--;
            }
            // blockCount describes a ready batch, not the CMD25 lifetime.
            // Stay selected until an explicit barrier or conflicting access.
            sdcard.state = SDCARD_STATE_READY;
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

static inline void sdcard_drainOperation(void)
{
    while (sdcard.initialized && sdcard.state != SDCARD_STATE_READY && sdcard.state != SDCARD_STATE_NOT_PRESENT) {
        sdcard_poll();
    }
}

static void sdcard_asyncFail(void)
{
#ifdef AFATFS_DEBUG
    sdcard_readStopReason(SDCARD_READ_STOP_IO_ERROR);
    sdcardSpi_captureFailure(sdcard.state);
#endif
    sdcardSpi_abortTransfer();
    memset(sdcardSpi_workspace(), 0, sizeof(sdcardSpiWorkspace_t));
    if (!sdcard.initialized) {
        // CSD bytes temporarily occupy the otherwise idle operation prefix.
        memset(&sdcard.pendingOperation, 0, sizeof(sdcard.pendingOperation));
        sdcard.numBlocks = 0;
        sdcard_failInitialization();
    } else {
        // A peripheral fault cannot safely resume CMD12 over the broken SPI.
        sdcard.multiRead = false;
        sdcard_completeOperation(false);
    }
}

/**
 * Waits up to SDCARD_MAXIMUM_BYTE_DELAY_FOR_CMD_REPLY bytes for the card to become ready, send a command to the card
 * with the given argument, waits up to SDCARD_MAXIMUM_BYTE_DELAY_FOR_CMD_REPLY bytes for a reply, and returns the
 * first non-0xFF byte of the reply.
 *
 * Returns -1 while pending, otherwise the response byte (0xFF on timeout).
 * Unlike spiWait in the original, each continuation yields to the caller.
 */
static inline uint32_t sdcard_commandAddress(uint32_t blockIndex)
{
    return sdcard.highCapacity ? blockIndex : blockIndex * SDCARD_BLOCK_SIZE;
}

static int sdcard_sendCommand(uint8_t code, uint32_t argument)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    uint8_t response;
    switch (work->commandPhase) {
        case 0: {
#ifdef AFATFS_DEBUG
            sdcard_readCommandAttempt(code);
#endif
            sdcard_select();
            work->scratch[0] = 0x40 | code;
            work->scratch[1] = argument >> 24;
            work->scratch[2] = argument >> 16;
            work->scratch[3] = argument >> 8;
            work->scratch[4] = argument;
            // SPI starts in CRC OFF mode; this driver never enables CMD59.
            // CMD0(0) and CMD8(0x1AB) both have wire CRC/end byte 0x95.
            // Other commands ignore CRC; keep the mandatory end bit set.
            work->scratch[5] = SDCARD_INITIALIZATION_COMMAND_CRC;
            work->responseCount = 0;
            work->commandPhase = code == SDCARD_COMMAND_GO_IDLE_STATE ||
                code == SDCARD_COMMAND_STOP_TRANSMISSION ? 2 : 1;
#ifdef AFATFS_DEBUG
            if (sdcardWriteStudy.active) {
                if (code == SDCARD_COMMAND_WRITE_MULTIPLE_BLOCK) {
                    work->value = sdcardWriteStudy.trace.spiUs;
                    sdcardWriteStudy.trace.cmd25Attempts++;
                } else if (code == SDCARD_COMMAND_WRITE_BLOCK) {
                    sdcardWriteStudy.trace.cmd24Attempts++;
                }
            }
#endif
            return -1;
        }
        case 1:
            if (sdcard_controlByte(idleByte) == idleByte) {
                work->commandPhase = 2;
                work->responseCount = 0;
            } else if (++work->responseCount == SDCARD_MAXIMUM_BYTE_DELAY_FOR_CMD_REPLY) {
                work->commandPhase = 0;
#ifdef AFATFS_DEBUG
                sdcard_readCommandResult(code, idleByte);
#endif
                return idleByte;
            }
            return -1;
        case 2:
            if (!sdcard_asyncTransfer(work->scratch, NULL, sizeof(work->scratch), false)) {
                return -1;
            }
            work->commandPhase = code == SDCARD_COMMAND_STOP_TRANSMISSION ? 3 : 4;
            return -1;
        case 3:
            sdcard_controlByte(idleByte);
            work->commandPhase = 4;
            return -1;
        default:
            response = sdcard_controlByte(idleByte);
            if (!(response & 0x80) || ++work->responseCount == SDCARD_MAXIMUM_BYTE_DELAY_FOR_CMD_REPLY) {
                work->commandPhase = 0;
#ifdef AFATFS_DEBUG
                sdcard_readCommandResult(code, response);
#endif
                return response;
            }
            return -1;
    }
}


/**
 * Transfer a complete block without waiting, then process one bounded CRC chunk.
 * The receive continuation below returns the original SUCCESS/WAITING/IN_PROGRESS/ERROR statuses.
 */
static bool sdcard_asyncData(bool writing)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    uint16_t count = SDCARD_BLOCK_SIZE - sdcard.offset;
    if (count > SDCARD_NON_DMA_CHUNK_SIZE) {
        count = SDCARD_NON_DMA_CHUNK_SIZE;
    }
    uint8_t *buffer = sdcard.pendingOperation.buffer + sdcard.offset;
    if (!work->index) {
        // Transfer a complete cache sector in one interrupt-backed operation,
        // as in SPI3_read/SPI3_write, then keep the existing
        // per-poll CRC budget. index is idle in this state's payload phase and
        // is reset on entry by sdcard_asyncState; no extra runtime flag needed.
        if (!writing && !work->pending) {
            work->normalizeWithCrc = true;
        }
        if (!sdcard_asyncTransfer(writing ? buffer : NULL, writing ? NULL : buffer, SDCARD_BLOCK_SIZE, true)) {
            return false;
        }
        work->index = true;
    }
    if (work->failed) {
        return false;
    }
#ifdef AFATFS_DEBUG
    uint32_t started = sdcard_traceActive() ? sdcardSpi_micros() : 0;
#endif
    if (!writing && work->normalizeWithCrc) {
        // A word arrives MSB-first but DR stores it little-endian. Read each
        // pair once, normalize in place and feed CRC in wire order. The same
        // 256-byte budget covers both operations; the rest stays unpublished.
        uint16_t index = 0;
#if !SDCARD_USE_DATA_CRC || defined(AFATFS_DEBUG)
        // Normalize two pairs per load/store when no fused CRC is needed.
        // memcpy preserves aliasing rules; the alignment check also avoids
        // requiring unaligned word accesses on a board with trapping enabled.
        if (!((uintptr_t)buffer % sizeof(uint32_t))) {
            for (; index + sizeof(uint32_t) <= count; index += sizeof(uint32_t)) {
                uint32_t value;
                memcpy(&value, buffer + index, sizeof(value));
                // The portable expression is not recognized as REV16 by the
                // installed ARM GCC. Select the single instruction explicitly;
                // XC16 and host builds retain the endian-independent fallback.
#if defined(__GNUC__) && defined(__ARM_ARCH) && __ARM_ARCH >= 6
                __asm__("rev16 %0, %0" : "+r"(value));
#else
                value = ((value & UINT32_C(0x00FF00FF)) << 8) |
                    ((value >> 8) & UINT32_C(0x00FF00FF));
#endif
                memcpy(buffer + index, &value, sizeof(value));
            }
        }
#endif
        // Retain the pair path for a 2-byte-aligned buffer or a trailing pair,
        // and retain the fused CRC path in production when CRC is enabled.
        for (; index < count; index += sizeof(uint16_t)) {
            uint8_t first = buffer[index + 1];
            uint8_t second = buffer[index];
            buffer[index] = first;
            buffer[index + 1] = second;
#if SDCARD_USE_DATA_CRC && !defined(AFATFS_DEBUG)
            sdcard.checksum = crc16(crc16(sdcard.checksum, first), second);
#endif
        }
#if SDCARD_USE_DATA_CRC
    } else {
        for (uint16_t index = 0; index < count; index++) {
            sdcard.checksum = crc16(sdcard.checksum, buffer[index]);
        }
#endif
    }
#ifdef AFATFS_DEBUG
    if (!writing && work->normalizeWithCrc) {
        if (sdcard_traceActive()) {
            sdcard_traceNormalize(started);
#if SDCARD_USE_DATA_CRC
            started = sdcardSpi_micros();
#endif
        }
#if SDCARD_USE_DATA_CRC
        // Debug measures the two costs separately; production keeps the fused
        // normalization/CRC pass above, with identical storage and poll budget.
        for (uint16_t index = 0; index < count; index++) {
            sdcard.checksum = crc16(sdcard.checksum, buffer[index]);
        }
#endif
    }
#endif
#if defined(AFATFS_DEBUG) && SDCARD_USE_DATA_CRC
    if (sdcard_traceActive()) {
        sdcard_traceCrc(started);
    }
#endif
    sdcard.offset += count;
    return sdcard.offset == SDCARD_BLOCK_SIZE;
}

static sdcardReceiveBlockStatus_e sdcard_receiveDataBlock(void)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    uint8_t response;
    if (sdcard.state == SDCARD_STATE_READING) {
        response = sdcard_controlByte(idleByte);
        if (response == idleByte) {
            return SDCARD_RECEIVE_BLOCK_WAITING;
        }
        if (response != startBlock) {
            return SDCARD_RECEIVE_ERROR;
        }
#ifdef AFATFS_DEBUG
        sdcard_traceWaitEnd();
#endif
        sdcard_asyncState(SDCARD_STATE_RECEIVING_READ);
    }
    if (!sdcard_asyncData(false)) {
        // Peripheral faults are retired by the central failure path, which
        // aborts the transfer before releasing its buffer or attempting CMD12.
        return SDCARD_RECEIVE_BLOCK_IN_PROGRESS;
    }
    work->receivedCrc = (uint16_t)sdcard_controlByte(idleByte) << 8;
    work->receivedCrc |= sdcard_controlByte(idleByte);
#ifdef AFATFS_DEBUG
    sdcard_readBlockChecked(!SDCARD_USE_DATA_CRC || work->receivedCrc == sdcard.checksum);
#endif
    return !SDCARD_USE_DATA_CRC || work->receivedCrc == sdcard.checksum
        ? SDCARD_RECEIVE_SUCCESS : SDCARD_RECEIVE_ERROR;
}

static void sdcard_sendDataBlockFinish(void)
{
#if SDCARD_USE_DATA_CRC
    sdcard_controlByte(sdcard.checksum >> 8);
    sdcard_controlByte((uint8_t)sdcard.checksum);
#else
    // CRC bytes still occupy two wire bytes, even when the card ignores them.
    sdcard_controlByte(idleByte);
    sdcard_controlByte(idleByte);
#endif
}

static int sdcard_asyncWriteStatus(void)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    if (!work->phase) {
        if (sdcard_controlByte(idleByte) != idleByte) {
            return -1;
        }
#ifdef AFATFS_DEBUG
        sdcard_traceWaitEnd();
#endif
        if (sdcard.multiWrite && sdcard.state == SDCARD_STATE_WAITING_FOR_WRITE) {
            return 1;
        }
        work->phase = 1;
    }
    if (work->phase == 1) {
        int status = sdcard_sendCommand(SDCARD_COMMAND_SEND_STATUS, 0);
        if (status < 0) {
            return -1;
        }
        if (status) {
            return 0;
        }
        work->phase = 2;
    }
    return sdcard_controlByte(idleByte) == 0;
}

/**
 * Begin sending a buffer of SDCARD_BLOCK_SIZE bytes to the SD card.
 */
static void sdcard_sendDataBlockBegin(void)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    sdcard_controlByte(idleByte);
    sdcard_controlByte(sdcard.multiWrite ? startMultiWrite : startBlock);
    work->phase = 2;
}

/* No persistent CID copy is required by the library backend API. */

static bool sdcard_parseCSD(const uint8_t *csd)
{
    // Decode CSD geometry without a persistent register buffer.
    if (!(csd[15] & 1)) {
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
        sectors = bytes / SDCARD_BLOCK_SIZE;
    } else {
        return false;
    }
    if (!sectors || sectors > UINT32_MAX) {
        return false;
    }
    sdcard.numBlocks = (uint32_t)(sectors);
    return true;

}

/**
 * Optional preinitialization entry point retained from the original driver.
 * The library starts setup through sdcardSpi_init.
 */


void sdcardSpi_preInit(void)
{
    // GPIO setup is deferred to sdcardSpi_init, as required by the board port.
}

/**
 * Begin the initialization process for the SD card. This must be called first before any other sdcard_ routine.
 */
static void sdcard_failInitialization(void)
{
    sdcard_deselect();
    sdcardSpi_portEnd();
    sdcard.state = SDCARD_STATE_NOT_PRESENT;
}

bool sdcardSpi_init(void)
{
    return sdcardSpi_initWithDma(false);
}

bool sdcardSpi_initWithDma(bool enabled)
{
    // Start only. sdcard_poll() owns initialization and reports readiness later.
    if (sdcard.initialized ||
        (sdcard.state > SDCARD_STATE_NOT_PRESENT && sdcard.state < SDCARD_STATE_READY)) {
        return false;
    }
    memset(&sdcard, 0, sizeof(sdcard));
    sdcardSpi_portInit();
    if (!sdcardSpi_configureDma(enabled)) {
        sdcard_failInitialization();
        return false;
    }
    // Prepare initialization. Restore SPI settings only after bus acquisition.
    FCLK_SLOW();
    sdcard.operationStartTime = sdcardSpi_millis();
    sdcard.operationStarted = true;
    sdcard.state = SDCARD_STATE_RESET;
    return true;
}


/*
 * Returns true if the card is ready to accept read/write commands.
 */
static bool sdcard_isReady(void)
{
  return sdcard.state == SDCARD_STATE_READY || sdcard.state == SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE;
}

/**
 * Send the stop-transmission token to complete a multi-block write.
 *
 * Returns:
 *     SDCARD_OPERATION_IN_PROGRESS - We're now waiting for that stop to complete, the card will enter
 *                                    the SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE state.
 *     SDCARD_OPERATION_SUCCESS     - The multi-block write finished immediately, the card will enter
 *                                    the SDCARD_READY state.
 *
 */
sdcardOperationStatus_e sdcard_endWriteBlocks(void)
{
    if (!sdcard.initialized || sdcard.state == SDCARD_STATE_NOT_PRESENT) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (sdcard.state != SDCARD_STATE_READY) {
        return SDCARD_OPERATION_BUSY;
    }
    if (sdcard.multiWrite) {
#ifdef AFATFS_DEBUG
        sdcard_traceStopReason(SDCARD_WRITE_STOP_EXPLICIT);
#endif
        sdcard.state = SDCARD_STATE_STOP_WRITE_TOKEN;
        sdcard.operationStarted = false;
        return SDCARD_OPERATION_IN_PROGRESS;
    }
    return SDCARD_OPERATION_SUCCESS;
}

/**
 * Call periodically for the SD card to perform in-progress transfers.
 *
 * Returns true if the card is ready to accept commands.
 */
static bool sdcardSpi_poll(void)
{
    sdcardSpiWorkspace_t *work = sdcardSpi_workspace();
    uint8_t response;
    int result;
    uint32_t timeout = sdcard.state == SDCARD_STATE_INITIALIZATION_CSD_TOKEN ? readTimeout
        : !sdcard.initialized ? initializationTimeout
        : ((sdcard.state == SDCARD_STATE_READING || sdcard.state == SDCARD_STATE_RECEIVING_READ ||
            sdcard.state == SDCARD_STATE_STOP_READ_COMMAND || sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ)
                ? readTimeout : writeTimeout);
    if (sdcard.state == SDCARD_STATE_NOT_PRESENT) {
        return false;
    }
    if (!work->busAcquired && !sdcard.selected && !work->pending && !work->release && !work->failed &&
        sdcard.state != SDCARD_STATE_READY && spiIsBusy()) {
        // Arbitration is not a card timeout. Keep queued ownership and retry
        // next poll; selected streams and their release clocks never yield here.
        sdcard.operationStarted = false;
        return false;
    }
    if (!sdcard.operationStarted && sdcard.state != SDCARD_STATE_READY) {
        sdcard.operationStartTime = sdcardSpi_millis();
        sdcard.operationStarted = true;
    }
    if (work->failed || (sdcard.state != SDCARD_STATE_READY &&
        sdcard_timedOut(timeout))) {
        if (!work->failed && sdcard.initialized && sdcard.multiRead &&
            sdcard.state == SDCARD_STATE_READING && !work->pending) {
            // A missing data token leaves SPI usable and CMD18 active.
            // Stop the stream asynchronously before reporting this block failed.
            sdcard_completeOperation(false);
            return false;
        }
        sdcard_asyncFail();
        return false;
    }
    // Finish the CS-high release clocks before selecting a new transaction.
    if (work->release) {
        sdcard_controlByte(idleByte);
        work->release = false;
        work->busAcquired = false;
        return false;
    }
    if (!work->busAcquired && !sdcard.selected && sdcard.state != SDCARD_STATE_READY &&
        !(sdcard.state == SDCARD_STATE_INITIALIZATION_RECEIVE_CSD && work->phase == 3)) {
        if (!sdcardSpi_acquire(sdcard.initialized ? BENCH_SD_SPI_HZ : SDCARD_MAX_SPI_INIT_CLK_HZ)) {
            sdcard_asyncFail();
            return false;
        }
        work->busAcquired = true;
    }
    switch (sdcard.state) {
        case SDCARD_STATE_RESET:
            // Like the original SPI3 dummy receive: clock 0xFF with CS high.
            // No user operation exists yet, so borrow its prefix as RX scratch.
            if (sdcard_asyncTransfer(NULL, (uint8_t *)&sdcard.pendingOperation,
                    SDCARD_INIT_NUM_DUMMY_BYTES, false)) {
                memset(&sdcard.pendingOperation, 0, sizeof(sdcard.pendingOperation));
                // Yield the CS-high bus between startup clocks and CMD0.
                // The next poll checks spiIsBusy and reacquires at init speed,
                // even if another device changed the SPI settings meanwhile.
                work->busAcquired = false;
                sdcard.operationStarted = false;
                sdcard_asyncState(SDCARD_STATE_CARD_SET_IDLE);
            }
            break;
        case SDCARD_STATE_CARD_SET_IDLE:
            result = sdcard_sendCommand(SDCARD_COMMAND_GO_IDLE_STATE, 0);
            if (result >= 0) {
                sdcard_deselect();
                if (result == idleResponse) {
                    sdcard_asyncState(SDCARD_STATE_VALIDATE_INTERFACE);
                }
            }
            break;
        case SDCARD_STATE_VALIDATE_INTERFACE:
            if (!work->phase) {
                result = sdcard_sendCommand(SDCARD_COMMAND_SEND_IF_COND, SDCARD_IF_COND_ARGUMENT);
                if (result < 0) {
                    break;
                }
                if (result == (idleResponse | illegalCommand)) {
                    sdcard.versionTwo = false;
                    sdcard.operationStartTime = sdcardSpi_millis();
                    sdcard_deselect();
                    sdcard_asyncState(SDCARD_STATE_CARD_INIT_APP_PREFIX);
                    break;
                }
                if (result != idleResponse) {
                    sdcard_asyncFail();
                    break;
                }
                work->value = 0;
                work->phase = 1;
            }
            response = sdcard_controlByte(idleByte);
            work->value = (work->value << 8) | response;
            if (++work->index == 4) {
                sdcard.versionTwo = work->value == SDCARD_IF_COND_ARGUMENT;
                if (!sdcard.versionTwo) {
                    sdcard_asyncFail();
                    break;
                }
                sdcard_deselect();
                sdcard.operationStartTime = sdcardSpi_millis();
                sdcard_asyncState(SDCARD_STATE_CARD_INIT_APP_PREFIX);
            }
            break;
        case SDCARD_STATE_CARD_INIT_APP_PREFIX:
            result = sdcard_sendCommand(SDCARD_COMMAND_APP_CMD, 0);
            if (result >= 0) {
                sdcard_deselect();
                if (result == 0 || result == idleResponse) {
                    sdcard_asyncState(SDCARD_STATE_CARD_INIT_IN_PROGRESS);
                } else {
                    sdcard_asyncFail();
                }
            }
            break;
        case SDCARD_STATE_CARD_INIT_IN_PROGRESS:
            result = sdcard_sendCommand(SDCARD_ACOMMAND_SEND_OP_COND, sdcard.versionTwo ? highCapacityBit : 0);
            if (result >= 0) {
                sdcard_deselect();
                if (result == 0) {
                    sdcard_asyncState(SDCARD_STATE_INITIALIZATION_READ_OCR);
                } else if (result == idleResponse) {
                    sdcard_asyncState(SDCARD_STATE_CARD_INIT_APP_PREFIX);
                } else {
                    sdcard_asyncFail();
                }
            }
            break;
        case SDCARD_STATE_INITIALIZATION_READ_OCR:
            if (!work->phase) {
                result = sdcard_sendCommand(SDCARD_COMMAND_READ_OCR, 0);
                if (result < 0) {
                    break;
                }
                if (result) {
                    sdcard_asyncFail();
                    break;
                }
                work->phase = 1;
                work->value = 0;
            }
            response = sdcard_controlByte(idleByte);
            work->value = (work->value << 8) | response;
            if (++work->index == 4) {
                if (!(work->value & poweredUpBit) || !(work->value & 0x00300000UL)) {
                    sdcard_asyncFail();
                    break;
                }
                sdcard.highCapacity = sdcard.versionTwo && (work->value & highCapacityBit);
                sdcard_deselect();
                sdcard_asyncState(sdcard.highCapacity ? SDCARD_STATE_INITIALIZATION_SEND_CSD
                                                     : SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH);
            }
            break;
        case SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH:
        case SDCARD_STATE_INITIALIZATION_SEND_CSD:
            result = sdcard_sendCommand(sdcard.state == SDCARD_STATE_INITIALIZATION_SEND_CSD
                    ? SDCARD_COMMAND_SEND_CSD : SDCARD_COMMAND_SET_BLOCKLEN,
                sdcard.state == SDCARD_STATE_INITIALIZATION_SEND_CSD ? 0 : SDCARD_BLOCK_SIZE);
            if (result >= 0) {
                if (result) {
                    sdcard_asyncFail();
                } else if (sdcard.state == SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH) {
                    sdcard_deselect();
                    sdcard_asyncState(SDCARD_STATE_INITIALIZATION_SEND_CSD);
                } else {
                    sdcard.operationStartTime = sdcardSpi_millis();
                    sdcard_asyncState(SDCARD_STATE_INITIALIZATION_CSD_TOKEN);
                }
            }
            break;
        case SDCARD_STATE_INITIALIZATION_CSD_TOKEN:
            response = sdcard_controlByte(idleByte);
            if (response == startBlock) {
#ifdef AFATFS_DEBUG
                sdcard_traceWaitEnd();
#endif
                sdcard_asyncState(SDCARD_STATE_INITIALIZATION_RECEIVE_CSD);
            } else if (response != idleByte) {
                sdcard_asyncFail();
            }
            break;
        case SDCARD_STATE_INITIALIZATION_RECEIVE_CSD:
            if (!work->phase) {
                // No user operation or published capacity exists during init.
                uint8_t *csd = (uint8_t *)&sdcard;
                if (!sdcard_asyncTransfer(NULL, csd, SDCARD_CSD_REGISTER_BYTES, true)) {
                    break;
                }
#if SDCARD_USE_DATA_CRC
                sdcard.checksum = 0;
                for (unsigned index = 0; index < SDCARD_CSD_REGISTER_BYTES; index++) {
                    sdcard.checksum = crc16(sdcard.checksum, csd[index]);
                }
#endif
                work->phase = 1;
            }
            if (work->phase < 3) {
                response = sdcard_controlByte(idleByte);
                if (work->phase == 1) {
                    work->receivedCrc = (uint16_t)response << 8;
                    work->phase = 2;
                } else {
                    work->receivedCrc |= response;
                    bool valid = (!SDCARD_USE_DATA_CRC || work->receivedCrc == sdcard.checksum) &&
                        sdcard_parseCSD((const uint8_t *)&sdcard);
                    memset(&sdcard.pendingOperation, 0, sizeof(sdcard.pendingOperation));
                    if (!valid) {
                        sdcard_asyncFail();
                        break;
                    }
                    sdcard_deselect();
                    work->phase = 3;
                }
            } else if (work->phase == 3) {
                FCLK_FAST();
                sdcard.initialized = true;
                sdcard_asyncState(SDCARD_STATE_READY);
            }
            break;
        case SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE:
        case SDCARD_STATE_READ_COMMAND:
        case SDCARD_STATE_WRITE_COMMAND:
        case SDCARD_STATE_STOP_READ_COMMAND: {
            uint8_t command = SDCARD_COMMAND_STOP_TRANSMISSION;
            uint32_t argument = 0;
            if (sdcard.state == SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE) {
                command = SDCARD_COMMAND_WRITE_MULTIPLE_BLOCK;
                argument = sdcard_commandAddress(sdcard.multiWriteNextBlock);
            } else if (sdcard.state != SDCARD_STATE_STOP_READ_COMMAND) {
                command = sdcard.state == SDCARD_STATE_WRITE_COMMAND ? SDCARD_COMMAND_WRITE_BLOCK
                    : (sdcard.multiReadBlocksRemain > 1 ? SDCARD_COMMAND_READ_MULTIPLE_BLOCK
                                                       : SDCARD_COMMAND_READ_SINGLE_BLOCK);
                argument = sdcard_commandAddress(sdcard.pendingOperation.blockIndex);
            }
            result = sdcard_sendCommand(command, argument);
            if (result < 0) {
                break;
            }
            if (result) {
                sdcard.multiRead = false;
                sdcard_completeOperation(false);
                break;
            }
            sdcard.operationStartTime = sdcardSpi_millis();
            if (sdcard.state == SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE) {
                sdcard.multiWrite = true;
#ifdef AFATFS_DEBUG
                if (sdcardWriteStudy.active) {
                    sdcardWriteStudy.trace.cmd25Accepted++;
                    sdcard_traceSessionBegin(sdcard.multiWriteNextBlock, sdcard.multiWriteBlocksRemain, false);
                    sdcardWriteStudy.current.spiUs = sdcardWriteStudy.trace.spiUs - work->value;
                }
#endif
                sdcard_asyncState(SDCARD_STATE_READY);
            } else if (sdcard.state == SDCARD_STATE_WRITE_COMMAND) {
#ifdef AFATFS_DEBUG
                if (sdcardWriteStudy.active) {
                    sdcardWriteStudy.trace.cmd24Accepted++;
                }
#endif
                sdcard_asyncState(SDCARD_STATE_SENDING_WRITE);
            } else if (sdcard.state == SDCARD_STATE_READ_COMMAND) {
                sdcard.multiRead = sdcard.multiReadBlocksRemain > 1;
                sdcard_asyncState(SDCARD_STATE_READING);
#ifdef AFATFS_DEBUG
                sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_READ_TOKEN);
#endif
                goto readToken;
            } else {
                sdcard_asyncState(SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ);
#ifdef AFATFS_DEBUG
                sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_READ_STOP);
#endif
                goto readStopBusy;
            }
            break;
        }
        case SDCARD_STATE_SENDING_WRITE:
            if (work->phase < 2) {
                sdcard_sendDataBlockBegin();
            }
            if (work->phase == 2) {
                if (!sdcard_asyncData(true)) {
                    break;
                }
                work->phase = 3;
            }
            sdcard_sendDataBlockFinish();
#ifdef AFATFS_DEBUG
            if (sdcardWriteStudy.active) {
                if (sdcard.multiWrite) {
                    sdcardWriteStudy.trace.cmd25SentBlocks++;
                    if (sdcardWriteStudy.sessionOpen) {
                        sdcardWriteStudy.current.sentBlocks++;
                    }
                } else {
                    sdcardWriteStudy.trace.cmd24SentBlocks++;
                }
            }
#endif
            sdcard.operationStartTime = sdcardSpi_millis();
            sdcard_asyncState(SDCARD_STATE_WRITE_RESPONSE);
#ifdef AFATFS_DEBUG
            sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_RESPONSE);
#endif
            break;
        case SDCARD_STATE_WRITE_RESPONSE:
            response = sdcard_controlByte(idleByte);
            if (work->phase) {
                sdcard.operationStartTime = sdcardSpi_millis();
                sdcard_asyncState(SDCARD_STATE_WAITING_FOR_WRITE);
#ifdef AFATFS_DEBUG
                sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_PROGRAM);
#endif
            } else if (response != idleByte) {
                if ((response & dataResponseMask) != acceptedData) {
                    sdcard_completeOperation(false);
                } else {
#ifdef AFATFS_DEBUG
                    sdcard_traceWaitEnd();
#endif
                    work->phase = 1; // One N_BR byte before examining busy.
                }
            }
            break;
        case SDCARD_STATE_WAITING_FOR_WRITE:
        case SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE:
            result = sdcard_asyncWriteStatus();
            if (result >= 0) {
                work->phase = 0;
                if (sdcard.state == SDCARD_STATE_WAITING_FOR_WRITE) {
                    sdcard_completeOperation(result != 0);
                } else {
                    sdcard.multiWrite = false;
                    sdcard.multiWriteBlocksRemain = 0;
                    sdcard.state = result ? SDCARD_STATE_READY : SDCARD_STATE_NOT_PRESENT;
                    sdcard_deselect();
#ifdef AFATFS_DEBUG
                    if (sdcardWriteStudy.active) {
                        sdcardWriteStudy.trace.stopCompletions++;
                    }
                    sdcard_traceSessionEnd(result ? SDCARD_WRITE_SESSION_STOPPED : SDCARD_WRITE_SESSION_STATUS_ERROR);
#endif
                }
            }
            break;
        case SDCARD_STATE_READING:
        case SDCARD_STATE_RECEIVING_READ:
readToken:
            switch (sdcard_receiveDataBlock()) {
                case SDCARD_RECEIVE_SUCCESS:
                    sdcard_completeOperation(true);
                    break;
                case SDCARD_RECEIVE_BLOCK_WAITING:
                case SDCARD_RECEIVE_BLOCK_IN_PROGRESS:
                    // The central timeout check applies before the next retry.
                    break;
                case SDCARD_RECEIVE_ERROR:
                    sdcard_completeOperation(false);
                    break;
            }
            break;
        case SDCARD_STATE_STOP_WRITE_TOKEN:
            sdcard_controlByte(work->phase == 1 ? stopMultiWrite : idleByte);
#ifdef AFATFS_DEBUG
            if (work->phase == 1 && sdcardWriteStudy.active) {
                sdcardWriteStudy.trace.stopTokens++;
            }
#endif
            if (++work->phase == 3) {
                sdcard.operationStartTime = sdcardSpi_millis();
                sdcard_asyncState(SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE);
#ifdef AFATFS_DEBUG
                sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_STOP);
#endif
            }
            break;
        case SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ:
readStopBusy:
            if (sdcard_controlByte(idleByte) == idleByte) {
#ifdef AFATFS_DEBUG
                sdcard_traceWaitEnd();
                sdcard_readStopComplete();
#endif
                sdcard.multiRead = false;
                if (sdcard.pendingOperation.buffer) {
                    sdcard_completeOperation(!sdcard.readFailed);
                } else {
#ifdef AFATFS_DEBUG
                    sdcard_readSessionEnd(!sdcard.readFailed);
#endif
                    sdcard_asyncState(SDCARD_STATE_READY);
                    sdcard_deselect();
                }
            }
            break;
        default:
            break;
    }
    return sdcard.state == SDCARD_STATE_READY && !work->release;
}

static bool sdcard_validRange(uint32_t first, uint32_t count)
{
    return sdcard.initialized && sdcard.state != SDCARD_STATE_NOT_PRESENT && count && first < sdcard.numBlocks &&
        count <= sdcard.numBlocks - first;
}

static inline bool sdcard_prepareSession(bool writing, uint32_t blockIndex)
{
    if (sdcard.multiWrite && (!writing || blockIndex != sdcard.multiWriteNextBlock)) {
#ifdef AFATFS_DEBUG
        sdcard_traceStopReason(writing ? SDCARD_WRITE_STOP_NONCONTIGUOUS : SDCARD_WRITE_STOP_READ_SWITCH);
#endif
        sdcard_endWriteBlocks();
        return false;
    }
    if (sdcard.multiRead && (writing || blockIndex != sdcard.multiReadNextBlock)) {
#ifdef AFATFS_DEBUG
        sdcard_readStopReason(writing ? SDCARD_READ_STOP_WRITE_SWITCH : SDCARD_READ_STOP_NONCONTIGUOUS);
#endif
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
#ifdef AFATFS_DEBUG
    if (!writing) {
        sdcard_readQueued();
    }
#endif
    sdcard.operationStarted = false;
    sdcard.state = writing ? (sdcard.multiWrite ? SDCARD_STATE_SENDING_WRITE : SDCARD_STATE_WRITE_COMMAND)
                            : (sdcard.multiRead ? SDCARD_STATE_READING : SDCARD_STATE_READ_COMMAND);
    if (!writing && sdcard.multiRead) {
#ifdef AFATFS_DEBUG
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_READ_TOKEN);
#endif
    }
}

/**
 * Write the 512-byte block from the given buffer into the block with the given index.
 *
 * If the write does not complete immediately, your callback will be called later. If the write was successful, the
 * buffer pointer will be the same buffer you originally passed in, otherwise the buffer will be set to NULL.
 *
 * Returns:
 *     SDCARD_OPERATION_IN_PROGRESS - Your buffer is currently being transmitted to the card and your callback will be
 *                                    called later to report the completion. The buffer pointer must remain valid until
 *                                    that time.
 *     SDCARD_OPERATION_SUCCESS     - Your buffer has been transmitted to the card now.
 *     SDCARD_OPERATION_BUSY        - The card is already busy and cannot accept your write
 *     SDCARD_OPERATION_FAILURE     - Your write was rejected by the card, card will be reset
 */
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

/**
 * Begin writing a series of consecutive blocks beginning at the given block index. This will allow (but not require)
 * the SD card to pre-erase the number of blocks you specifiy, which can allow the writes to complete faster.
 *
 * Afterwards, just call sdcard_writeBlock() as normal to write those blocks consecutively.
 *
 * It's okay to abort the multi-block write at any time by writing to a non-consecutive address, or by performing a read.
 *
 * Returns:
 *     SDCARD_OPERATION_SUCCESS     - Multi-block write has been queued
 *     SDCARD_OPERATION_BUSY        - The card is already busy and cannot accept your write
 *     SDCARD_OPERATION_FAILURE     - A fatal error occured, card will be reset
 */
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
    sdcard.multiWriteNextBlock = blockIndex;
    sdcard.multiWriteBlocksRemain = blockCount;
    sdcard.operationStarted = false;
    sdcard.state = SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE;
    return SDCARD_OPERATION_IN_PROGRESS;
}

/**
 * Read the 512-byte block with the given index into the given 512-byte buffer.
 *
 * When the read completes, your callback will be called. If the read was successful, the buffer pointer will be the
 * same buffer you originally passed in, otherwise the buffer will be set to NULL.
 *
 * You must keep the pointer to the buffer valid until the operation completes!
 *
 * Returns:
 *     true - The operation was successfully queued for later completion, your callback will be called later
 *     false - The operation could not be started due to the card being busy (try again later).
 */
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

/**
 * Returns true if the SD card has successfully completed its startup procedures.
 */
static bool sdcardSpi_isInitialized(void)
{
    return sdcard.initialized && sdcard.state != SDCARD_STATE_NOT_PRESENT;
}


#ifdef SDCARD_PROFILING

static void sdcardSpi_setProfilerCallback(sdcard_profilerCallback_c callback)
{
    sdcard.profiler = callback;
}

#endif

/**
 * Detect if a SD card is physically present in the memory slot.
 */
bool sdcard_isInserted(void)
{
    return true;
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

sdcardOperationStatus_e sdcard_finishWrites(void)
{
    return sdcard_endWriteBlocks();
}

bool sdcard_poll(void)
{
    return sdcardSpi_poll();
}

bool sdcard_isFunctional(void)
{
    return sdcardSpi_isFunctional();
}

bool sdcard_isInitialized(void)
{
    return sdcardSpi_isInitialized();
}


// Read sessions, lifecycle and counters added by the current library API.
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
#ifdef AFATFS_DEBUG
        sdcard_readStopReason(SDCARD_READ_STOP_EXPLICIT);
#endif
        sdcard.readFailed = false;
        sdcard.state = SDCARD_STATE_STOP_READ_COMMAND;
        sdcard.operationStarted = false;
        return SDCARD_OPERATION_IN_PROGRESS;
    }
    return SDCARD_OPERATION_SUCCESS;
}

bool sdcard_isReadBlockInSequence(uint32_t blockIndex)
{
    return sdcard.initialized && sdcard.state == SDCARD_STATE_READY && !sdcard.multiWrite && sdcard.multiReadBlocksRemain &&
        sdcard.multiReadNextBlock == blockIndex;
}

void sdcardSpi_shutdown(void)
{
    sdcard_reset();
    sdcardSpi_portEnd();
    sdcard.initialized = false;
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

#if defined(AFATFS_DEBUG)
bool sdcard_isWaitingForCard(void)
{
    return sdcard.initialized && (sdcard.state == SDCARD_STATE_READING ||
        sdcard.state == SDCARD_STATE_WRITE_RESPONSE || sdcard.state == SDCARD_STATE_WAITING_FOR_WRITE ||
        sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ ||
        sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE);
}
#endif
