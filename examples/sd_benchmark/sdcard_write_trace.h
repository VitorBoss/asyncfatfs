#pragma once
#include "asyncfatfs_config.h"
#ifdef AFATFS_DEBUG
#include <stdbool.h>
#include <stdint.h>

#ifndef SDCARD_WRITE_TRACE_SESSION_CAPACITY
#define SDCARD_WRITE_TRACE_SESSION_CAPACITY 512
#endif
#if SDCARD_WRITE_TRACE_SESSION_CAPACITY < 1 || SDCARD_WRITE_TRACE_SESSION_CAPACITY > 65535
#error "SDCARD_WRITE_TRACE_SESSION_CAPACITY must fit the 16-bit session counter"
#endif
#define SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS 16
typedef enum {
    SDCARD_WRITE_WAIT_NONE,
    SDCARD_WRITE_WAIT_RESPONSE,
    SDCARD_WRITE_WAIT_PROGRAM,
    SDCARD_WRITE_WAIT_STOP,
    SDCARD_WRITE_WAIT_READ_TOKEN,
    SDCARD_WRITE_WAIT_READ_STOP,
    SDCARD_WRITE_WAIT_COUNT
} sdcardWriteWait_e;
typedef enum {
    SDCARD_WRITE_STOP_NONE,
    SDCARD_WRITE_STOP_HINT_END,
    SDCARD_WRITE_STOP_EXPLICIT,
    SDCARD_WRITE_STOP_READ_SWITCH,
    SDCARD_WRITE_STOP_NONCONTIGUOUS,
    SDCARD_WRITE_STOP_RESET
} sdcardWriteStopReason_e;
typedef enum {
    SDCARD_WRITE_SESSION_OPEN,
    SDCARD_WRITE_SESSION_STOPPED,
    SDCARD_WRITE_SESSION_STATUS_ERROR,
    SDCARD_WRITE_SESSION_ABORTED
} sdcardWriteSessionEnd_e;
typedef struct {
    uint32_t firstBlock;
    uint32_t plannedBlocks;
    uint32_t sentBlocks;
    uint32_t confirmedBlocks;
    uint32_t spiUs;
    uint32_t waitWallUs;
    uint32_t waitSpiUs;
    uint8_t stopReason;
    uint8_t end;
    uint8_t abortState;
    bool carried : 1;
} sdcardWriteSessionTrace_t;
typedef struct {
    uint32_t cmd25Attempts;
    uint32_t cmd25Accepted;
    uint32_t stopTokens;
    uint32_t stopCompletions;
    uint32_t abortedSessions;
    uint32_t cmd25SentBlocks;
    uint32_t cmd25ConfirmedBlocks;
    uint32_t cmd24Attempts;
    uint32_t cmd24Accepted;
    uint32_t cmd24SentBlocks;
    uint32_t cmd24ConfirmedBlocks;
    uint32_t failedBlocks;
    uint32_t spiUs;
    uint32_t spiBytes;
    uint32_t writePayloadUs;
    uint32_t readPayloadUs;
    uint32_t crcUs;
    uint32_t elapsedUs;
    uint32_t waitWallUs[SDCARD_WRITE_WAIT_COUNT];
    uint32_t waitSpiUs[SDCARD_WRITE_WAIT_COUNT];
    uint32_t finishedSessions;
    uint32_t minimumBlocks;
    uint32_t maximumBlocks;
    uint32_t droppedSessions;
    uint32_t blockHistogram[SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS + 2];
    uint16_t sessionCount;
    sdcardWriteSessionTrace_t sessions[SDCARD_WRITE_TRACE_SESSION_CAPACITY];
    sdcardWriteSessionTrace_t openSession;
    bool hasOpenSession : 1;
} sdcardWriteTrace_t;
#ifdef __cplusplus
extern "C" {
#endif
void sdcard_writeTraceBegin(void);
void sdcard_writeTraceEnd(void);
const sdcardWriteTrace_t *sdcard_writeTraceGet(void);
#ifdef __cplusplus
}
#endif
#endif
