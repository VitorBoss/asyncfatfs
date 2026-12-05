#pragma once
#include "asyncfatfs_config.h"
#ifdef AFATFS_DEBUG
#include <stdint.h>
#include <stdbool.h>
#include "utility/sdio_debug.h"

#ifndef ASYNCFATFS_SDIO_PROGRESS_CAPACITY
#define ASYNCFATFS_SDIO_PROGRESS_CAPACITY 16
#endif
#ifndef ASYNCFATFS_SDIO_IRQ_CAPACITY
#define ASYNCFATFS_SDIO_IRQ_CAPACITY 8
#endif
#ifndef ASYNCFATFS_SDIO_PROGRESS_INTERVAL_US
#define ASYNCFATFS_SDIO_PROGRESS_INTERVAL_US 1000U
#endif
#if ASYNCFATFS_SDIO_PROGRESS_CAPACITY < 0 || ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 32 || \
    ASYNCFATFS_SDIO_IRQ_CAPACITY < 0 || ASYNCFATFS_SDIO_IRQ_CAPACITY > 32
#error "Progress/IRQ capacity must be between 0 and 32"
#endif

typedef struct {
    uint32_t elapsedUs;
    sd_debug_snapshot_t hardware;
    uint8_t kind;
} sdioHardwareSample_t;

typedef struct {
    uint32_t ordinal;
    uint32_t plannedBytes;
    uint32_t dataCountZeroUs;
    uint32_t dmaPayloadCompleteUs;
    uint32_t dmaTcIrqUs;
    uint32_t dataEndIrqUs;
    uint32_t halReadyIrqUs;
    uint32_t omittedSamples;
    uint32_t omittedIrqs;
    uint16_t sampleCount;
    uint16_t irqCount;
    bool writing : 1;
    bool recorded : 1;
    bool dataCountZeroObserved : 1;
    bool dmaPayloadCompleteObserved : 1;
    bool dmaTcObserved : 1;
    bool dataEndObserved : 1;
    bool halReadyObserved : 1;
#if ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 0
    sdioHardwareSample_t samples[ASYNCFATFS_SDIO_PROGRESS_CAPACITY];
#endif
#if ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
    sdioHardwareSample_t irqs[ASYNCFATFS_SDIO_IRQ_CAPACITY];
#endif
} sdioHardwareTrace_t;

#ifndef ASYNCFATFS_SDIO_TRACE_CAPACITY
#define ASYNCFATFS_SDIO_TRACE_CAPACITY 64
#endif
#if ASYNCFATFS_SDIO_TRACE_CAPACITY < 0 || ASYNCFATFS_SDIO_TRACE_CAPACITY > 65535
#error "Trace capacity must be between 0 and 65535"
#endif
#define SDIO_TRACE_EXACT_BLOCK_BINS 16
#ifndef ASYNCFATFS_SDIO_PEAK_CAPACITY
#define ASYNCFATFS_SDIO_PEAK_CAPACITY 8
#endif
#if ASYNCFATFS_SDIO_PEAK_CAPACITY < 0 || ASYNCFATFS_SDIO_PEAK_CAPACITY > 64
#error "Peak trace capacity must be between 0 and 64"
#endif
#ifndef ASYNCFATFS_SDIO_SLOW_US
#define ASYNCFATFS_SDIO_SLOW_US 1000U
#endif

typedef enum {
    SDIO_TRACE_OPEN,
    SDIO_TRACE_COMPLETE,
    SDIO_TRACE_START_ERROR,
    SDIO_TRACE_IO_ERROR,
    SDIO_TRACE_TIMEOUT,
    SDIO_TRACE_ABORTED
} sdioTraceEnd_e;

// A session is one HAL DMA submission, including its stop/card-ready wait.
// Timing boundaries are foreground observations, not ISR timestamps.
typedef struct {
    uint32_t firstBlock;
    uint32_t plannedBlocks;
    uint32_t confirmedBlocks;
    uint32_t submitUs;
    uint32_t dmaWaitUs;
    uint32_t cardWaitUs;
    uint32_t pollUs;
    uint32_t elapsedUs;
    uint32_t error;
    uint32_t ordinal;
    uint32_t startedUs; // Relative to pass start; wrap-safe for short passes.
    uint32_t dataReadyUs; // First foreground observation of HAL/DMA ready.
    uint32_t maximumPollGapUs;
    uint32_t maximumPollUs;
    uint32_t slowSampleUs;
    uint32_t slowHalState;
    uint32_t slowStatus;
    uint32_t slowDataRemaining;
    uint8_t command;
    uint8_t end;
    bool carried : 1;
    bool dataReadyObserved : 1;
    bool slowSampleRecorded : 1;
} sdioSessionTrace_t;

// Counter deltas cover only this application request. Session records retain
// their whole lifetime; a session may have started before the request.
typedef struct {
    uint32_t index;
    uint32_t offset;
    uint32_t startedUs;
    uint32_t elapsedUs;
    uint32_t windowUs;
    uint32_t submitUs;
    uint32_t dmaWaitUs;
    uint32_t cardWaitUs;
    uint32_t pollUs;
    uint32_t completedSessions;
    uint32_t omittedSessions;
    uint16_t sessionCount;
    bool recorded : 1;
    bool openAtStart : 1;
    bool openAtEnd : 1;
    sdioSessionTrace_t openSession;
#if ASYNCFATFS_SDIO_PEAK_CAPACITY > 0
    sdioSessionTrace_t sessions[ASYNCFATFS_SDIO_PEAK_CAPACITY];
#endif
} sdioRequestTrace_t;

typedef struct {
    uint32_t attempts[4]; // CMD17, CMD18, CMD24, CMD25: HAL API submissions.
    uint32_t accepted[4];
    uint32_t submittedBlocks[2]; // Read, write; includes carried-in submissions.
    uint32_t confirmedBlocks[2];
    uint32_t failedBlocks[2];
    uint32_t abortedBlocks[2];
    uint32_t submitUs;
    uint32_t dmaWaitUs;
    uint32_t cardWaitUs;
    uint32_t pollUs;
    uint32_t elapsedUs;
    uint32_t finishedSessions;
    uint32_t abortedSessions;
    uint32_t carriedSessions;
    uint32_t minimumBlocks;
    uint32_t maximumBlocks;
    uint32_t droppedSessions;
    uint32_t blockHistogram[SDIO_TRACE_EXACT_BLOCK_BINS + 2];
    uint16_t sessionCount;
    bool writePass;
    bool hasOpenSession;
    sdioSessionTrace_t openSession;
    sdioSessionTrace_t slowestSession;
    sdioRequestTrace_t peakRequest;
    sdioHardwareTrace_t slowestHardware;
    sdioHardwareTrace_t peakHardware;
#if ASYNCFATFS_SDIO_TRACE_CAPACITY > 0
    sdioSessionTrace_t sessions[ASYNCFATFS_SDIO_TRACE_CAPACITY];
#endif
} sdioTrace_t;

typedef struct {
    uint32_t firstBlock;
    uint32_t blocks;
    uint32_t error;
    uint32_t halState;
    uint32_t status;
    uint32_t clockControl;
    uint32_t dataRemaining;
    uint32_t command;
    uint32_t argument;
    uint32_t response[4];
    uint8_t reason; // sdioTraceEnd_e; OPEN denotes initialization failure.
    bool writing;
    bool registersValid;
    bool recorded;
} sdioFailureTrace_t;

#ifdef __cplusplus
extern "C" {
#endif
// One shared pass trace: print/copy it before starting the next pass. Begin,
// End and Get never poll the card, submit commands or change I/O ownership.
void sdcard_sdioTraceBegin(bool writePass);
void sdcard_sdioTraceEnd(void);
const sdioTrace_t *sdcard_sdioTraceGet(void);
const sdioFailureTrace_t *sdcard_sdioFailureGet(void);
bool sdcard_sdioIsWaitingForCard(void);
// Pure observation: no card polling, I/O, buffer or filesystem ownership changes.
// Begin each measured write; retain=true freezes the new measured maximum.
void sdcard_sdioTraceRequestBegin(uint32_t index, uint32_t offset);
void sdcard_sdioTraceRequestEnd(uint32_t elapsedUs, bool retain);
#ifdef __cplusplus
}
#endif
#endif
