#pragma once
#include "asyncfatfs_config.h"
#ifdef AFATFS_DEBUG
#include <stdint.h>
#include <stdbool.h>

#ifndef SDCARD_READ_TRACE_SESSION_CAPACITY
#define SDCARD_READ_TRACE_SESSION_CAPACITY 512
#endif
#if SDCARD_READ_TRACE_SESSION_CAPACITY < 1 || SDCARD_READ_TRACE_SESSION_CAPACITY > 65535
#error "Read trace session capacity must fit the 16-bit counter"
#endif
#define SDCARD_READ_TRACE_EXACT_BLOCK_BINS 16

typedef enum {
    SDCARD_READ_WAIT_NONE,
    SDCARD_READ_WAIT_TOKEN,
    SDCARD_READ_WAIT_STOP,
    SDCARD_READ_WAIT_COUNT
} sdcardReadWait_e;

typedef enum {
    SDCARD_READ_STOP_NONE,
    SDCARD_READ_STOP_HINT_END,
    SDCARD_READ_STOP_EXPLICIT,
    SDCARD_READ_STOP_WRITE_SWITCH,
    SDCARD_READ_STOP_NONCONTIGUOUS,
    SDCARD_READ_STOP_CRC_ERROR,
    SDCARD_READ_STOP_IO_ERROR,
    SDCARD_READ_STOP_RESET
} sdcardReadStop_e;

typedef enum {
    SDCARD_READ_SESSION_OPEN,
    SDCARD_READ_SESSION_STOPPED,
    SDCARD_READ_SESSION_CRC_ERROR,
    SDCARD_READ_SESSION_STOP_ERROR,
    SDCARD_READ_SESSION_ABORTED
} sdcardReadSessionEnd_e;

typedef struct {
    uint32_t firstBlock;
    uint32_t plannedBlocks;
    uint32_t receivedBlocks;
    uint32_t confirmedBlocks;
    uint32_t spiUs;
    uint32_t crcUs;
    uint32_t waitWallUs;
    uint32_t waitSpiUs;
    uint32_t interrupts;
    uint8_t stopReason;
    uint8_t end;
    bool carried : 1;
} sdcardReadSessionTrace_t;

typedef struct {
    uint32_t spiUs;
    uint32_t spiBytes;
    uint32_t payloadUs;
    uint32_t crcUs;
    uint32_t interrupts;
    uint32_t elapsedUs;
    uint32_t cmd17Attempts;
    uint32_t cmd17Accepted;
    uint32_t cmd18Attempts;
    uint32_t cmd18Accepted;
    uint32_t cmd12Attempts;
    uint32_t cmd12Accepted;
    uint32_t stopCompletions;
    uint32_t stopErrors;
    uint32_t singleReceived;
    uint32_t singleConfirmed;
    uint32_t multipleReceived;
    uint32_t multipleConfirmed;
    uint32_t failedBlocks;
    uint32_t crcFailures;
    uint32_t waitWallUs[SDCARD_READ_WAIT_COUNT];
    uint32_t waitSpiUs[SDCARD_READ_WAIT_COUNT];
    uint32_t normalizeUs;
    uint32_t restoreUs;
    uint32_t finalizeUs;
    uint32_t finishedSessions;
    uint32_t abortedSessions;
    uint32_t minimumBlocks;
    uint32_t maximumBlocks;
    uint32_t droppedSessions;
    uint32_t blockHistogram[SDCARD_READ_TRACE_EXACT_BLOCK_BINS + 2];
    sdcardReadSessionTrace_t sessions[SDCARD_READ_TRACE_SESSION_CAPACITY];
    sdcardReadSessionTrace_t openSession;
    uint16_t sessionCount;
    bool hasOpenSession : 1;
} sdcardReadTrace_t;

#ifdef __cplusplus
extern "C" {
#endif
void sdcard_readTraceBegin(void);
void sdcard_readTraceEnd(void);
const sdcardReadTrace_t *sdcard_readTraceGet(void);
#ifdef __cplusplus
}
#endif
#endif
