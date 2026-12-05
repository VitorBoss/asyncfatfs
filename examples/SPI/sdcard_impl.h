/*
 * Structure based on the sdcard_impl.h / diskio.cpp supplied by the user,
 * originally from Cleanflight and Betaflight (GPL-3.0-or-later).
 * See LICENSE.sdcard in this directory for the original license notice.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "asyncfatfs_config.h"
#include "sdcard_standard.h"
#include "sdcard_write_trace.h"
#include "sdcard_read_trace.h"
#include "sdcard_spi_port.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "sdcard.h"
#ifdef __cplusplus
}
#endif

// Initialization states precede READY, as in the original diskio.cpp. Extra
// states split waits and CMD18/CMD12 handling into bounded poll steps.
typedef enum {
    SDCARD_STATE_NOT_PRESENT = 0,
    SDCARD_STATE_RESET,
    SDCARD_STATE_CARD_SET_IDLE,
    SDCARD_STATE_VALIDATE_INTERFACE,
    SDCARD_STATE_CARD_INIT_APP_PREFIX,
    SDCARD_STATE_CARD_INIT_IN_PROGRESS,
    SDCARD_STATE_INITIALIZATION_READ_OCR,
    SDCARD_STATE_INITIALIZATION_SET_BLOCK_LENGTH,
    SDCARD_STATE_INITIALIZATION_SEND_CSD,
    SDCARD_STATE_INITIALIZATION_CSD_TOKEN,
    SDCARD_STATE_INITIALIZATION_RECEIVE_CSD,
    SDCARD_STATE_READY,
    SDCARD_STATE_READ_COMMAND,
    SDCARD_STATE_READING,
    SDCARD_STATE_RECEIVING_READ,
    SDCARD_STATE_STOP_READ_COMMAND,
    SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ,
    SDCARD_STATE_WRITE_COMMAND,
    SDCARD_STATE_SENDING_WRITE,
    SDCARD_STATE_WRITE_RESPONSE,
    SDCARD_STATE_WAITING_FOR_WRITE,
    SDCARD_STATE_STOP_WRITE_TOKEN,
    SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE,
    SDCARD_STATE_BEGIN_MULTIPLE_BLOCK_WRITE
} sdcardState_e;

typedef struct sdcard_t {
    // Keep the original pending-operation prefix. Pointer-aligned members come
    // first; this prefix has no trailing padding in the previously used ABIs.
    struct {
        sdcard_operationCompleteCallback_c callback;
        uint8_t *buffer;
        uint32_t callbackData;
        uint32_t blockIndex;
    } pendingOperation;
    uint32_t numBlocks;
    uint32_t operationStartTime;
    uint32_t multiWriteNextBlock;
    // Initial batch hint, saturated at zero; zero does not close CMD25.
    uint32_t multiWriteBlocksRemain;
    uint32_t multiReadNextBlock;
    uint32_t multiReadBlocksRemain;
    uint32_t reads;
    uint32_t writes;
    uint16_t offset;
    uint16_t checksum;
    // An enum's width differs between XC16 and ARM. Store the state in one byte
    // without requiring -fshort-enums. No on-disk data uses this runtime layout.
    uint8_t state;
    bool initialized : 1;
    bool selected : 1;
    bool highCapacity : 1;
    bool writing : 1;
    bool multiWrite : 1;
    bool multiRead : 1;
    bool readFailed : 1;
    bool versionTwo : 1;
    // Timer starts only once the queued operation can acquire the bus.
    bool operationStarted : 1;
} sdcard_t;

// CID metadata, persistent CSD storage and the unused vtable from the supplied
// header are intentionally not allocated: the library uses direct sdcard.h
// entry points and capacity only. CSD is parsed from a local 16-byte array.
// This keeps the same fields and storage as the preceding benchmark driver.
#ifdef __cplusplus
extern "C" {
#endif

extern sdcard_t sdcard;
void sdcardSpi_preInit(void);
bool sdcard_isInserted(void);
sdcardOperationStatus_e sdcard_finishWrites(void);
bool sdcardSpi_init(void);
bool sdcardSpi_initWithDma(bool enabled);
void sdcardSpi_shutdown(void);
bool sdcard_isFunctional(void);
bool sdcard_isInitialized(void);
#ifdef AFATFS_DEBUG
bool sdcard_isWaitingForCard(void);
#endif
uint32_t sdcard_getBlockCount(void);
uint32_t sdcard_getReadCount(void);
uint32_t sdcard_getWriteCount(void);

#ifdef __cplusplus
}
#endif
