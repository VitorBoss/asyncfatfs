// SPI tracing wrappers; keep these macros local to the driver translation unit.
// This is an implementation fragment, not a standalone translation unit.
#ifdef AFATFS_DEBUG
static struct {
    sdcardWriteTrace_t trace;
    sdcardWriteSessionTrace_t current;
    uint32_t waitStarted;
    uint32_t waitSpiStarted;
    uint32_t passStarted;
    uint8_t waitKind;
    bool active : 1;
    bool sessionOpen : 1;
} sdcardWriteStudy;

#include "diskio_read_trace.inc"

static void sdcard_traceWaitEnd(void)
{
    if (sdcardReadStudy.active) {
        sdcard_readWaitEnd();
        return;
    }
    if (!sdcardWriteStudy.active || sdcardWriteStudy.waitKind == SDCARD_WRITE_WAIT_NONE) {
        return;
    }
    uint32_t elapsed = sdcardSpi_micros() - sdcardWriteStudy.waitStarted;
    uint32_t spi = sdcardWriteStudy.trace.spiUs - sdcardWriteStudy.waitSpiStarted;
    sdcardWriteStudy.trace.waitWallUs[sdcardWriteStudy.waitKind] += elapsed;
    sdcardWriteStudy.trace.waitSpiUs[sdcardWriteStudy.waitKind] += spi;
    if (sdcardWriteStudy.sessionOpen) {
        sdcardWriteStudy.current.waitWallUs += elapsed;
        sdcardWriteStudy.current.waitSpiUs += spi;
    }
    sdcardWriteStudy.waitKind = SDCARD_WRITE_WAIT_NONE;
}

static void sdcard_traceWaitBegin(uint8_t kind)
{
    if (sdcardReadStudy.active) {
        if (kind == SDCARD_WRITE_WAIT_READ_TOKEN || kind == SDCARD_WRITE_WAIT_READ_STOP) {
            sdcard_readWaitBegin(kind == SDCARD_WRITE_WAIT_READ_TOKEN ? SDCARD_READ_WAIT_TOKEN : SDCARD_READ_WAIT_STOP);
        }
        return;
    }
    if (!sdcardWriteStudy.active) {
        return;
    }
    sdcard_traceWaitEnd();
    sdcardWriteStudy.waitStarted = sdcardSpi_micros();
    sdcardWriteStudy.waitSpiStarted = sdcardWriteStudy.trace.spiUs;
    sdcardWriteStudy.waitKind = kind;
}

static void sdcard_traceSessionBegin(uint32_t first, uint32_t planned, bool carried)
{
    if (!sdcardWriteStudy.active) {
        return;
    }
    memset(&sdcardWriteStudy.current, 0, sizeof(sdcardWriteStudy.current));
    sdcardWriteStudy.current.firstBlock = first;
    sdcardWriteStudy.current.plannedBlocks = planned;
    sdcardWriteStudy.current.carried = carried;
    sdcardWriteStudy.sessionOpen = true;
}

static void sdcard_traceStopReason(uint8_t reason)
{
    if (sdcardWriteStudy.active && sdcardWriteStudy.sessionOpen &&
        sdcardWriteStudy.current.stopReason == SDCARD_WRITE_STOP_NONE) {
        sdcardWriteStudy.current.stopReason = reason;
    }
}

static void sdcard_traceSessionEnd(uint8_t ending)
{
    if (!sdcardWriteStudy.active || !sdcardWriteStudy.sessionOpen) {
        return;
    }
    sdcard_traceWaitEnd();
    sdcardWriteTrace_t *trace = &sdcardWriteStudy.trace;
    sdcardWriteStudy.current.end = ending;
    sdcardWriteStudy.current.abortState = ending == SDCARD_WRITE_SESSION_ABORTED ? sdcard.state : 0;
    if (ending == SDCARD_WRITE_SESSION_ABORTED) {
        trace->abortedSessions++;
    }
    uint32_t blocks = sdcardWriteStudy.current.confirmedBlocks;
    uint32_t bucket = blocks > SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS ? SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS + 1 : blocks;
    trace->blockHistogram[bucket]++;
    if (!trace->finishedSessions || blocks < trace->minimumBlocks) {
        trace->minimumBlocks = blocks;
    }
    if (blocks > trace->maximumBlocks) {
        trace->maximumBlocks = blocks;
    }
    trace->finishedSessions++;
    if (trace->sessionCount < SDCARD_WRITE_TRACE_SESSION_CAPACITY) {
        trace->sessions[trace->sessionCount++] = sdcardWriteStudy.current;
    } else {
        trace->droppedSessions++;
    }
    sdcardWriteStudy.sessionOpen = false;
}

void sdcard_writeTraceBegin(void)
{
    sdcard_readTraceEnd();
    memset(&sdcardWriteStudy, 0, sizeof(sdcardWriteStudy));
    sdcardWriteStudy.active = true;
    sdcardWriteStudy.passStarted = sdcardSpi_micros();
    if (sdcard.multiWrite) {
        sdcard_traceSessionBegin(sdcard.multiWriteNextBlock, sdcard.multiWriteBlocksRemain, true);
    }
    if (sdcard.state == SDCARD_STATE_WRITE_RESPONSE) {
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_RESPONSE);
    } else if (sdcard.state == SDCARD_STATE_WAITING_FOR_WRITE) {
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_PROGRAM);
    } else if (sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_WRITE) {
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_STOP);
    } else if (sdcard.state == SDCARD_STATE_READING) {
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_READ_TOKEN);
    } else if (sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ) {
        sdcard_traceWaitBegin(SDCARD_WRITE_WAIT_READ_STOP);
    }
}

void sdcard_writeTraceEnd(void)
{
    if (!sdcardWriteStudy.active) {
        return;
    }
    sdcard_traceWaitEnd();
    sdcardWriteStudy.trace.elapsedUs = sdcardSpi_micros() - sdcardWriteStudy.passStarted;
    sdcardWriteStudy.trace.hasOpenSession = sdcardWriteStudy.sessionOpen;
    sdcardWriteStudy.trace.openSession = sdcardWriteStudy.current;
    sdcardWriteStudy.active = false;
}

const sdcardWriteTrace_t *sdcard_writeTraceGet(void)
{
    return &sdcardWriteStudy.trace;
}

static void sdcard_traceSpi(uint32_t started, uint32_t bytes, bool payload)
{
    uint32_t elapsed = sdcardSpi_micros() - started;
    if (sdcardReadStudy.active) {
        sdcardReadStudy.trace.spiUs += elapsed;
        sdcardReadStudy.trace.spiBytes += bytes;
        if (sdcardReadStudy.sessionOpen) {
            sdcardReadStudy.current.spiUs += elapsed;
        }
        if (payload && sdcard.state == SDCARD_STATE_RECEIVING_READ) {
            sdcardReadStudy.trace.payloadUs += elapsed;
        }
        return;
    }
    sdcardWriteStudy.trace.spiUs += elapsed;
    sdcardWriteStudy.trace.spiBytes += bytes;
    if (sdcardWriteStudy.sessionOpen) {
        sdcardWriteStudy.current.spiUs += elapsed;
    }
    if (payload) {
        if (sdcard.state == SDCARD_STATE_SENDING_WRITE) {
            sdcardWriteStudy.trace.writePayloadUs += elapsed;
        } else if (sdcard.state == SDCARD_STATE_RECEIVING_READ) {
            sdcardWriteStudy.trace.readPayloadUs += elapsed;
        }
    }
}

#endif

