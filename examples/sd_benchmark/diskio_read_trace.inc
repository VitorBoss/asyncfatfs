// Read-pass and CMD18 session diagnostics. Never advance the protocol here.
#ifdef AFATFS_DEBUG
static struct {
    sdcardReadTrace_t trace;
    sdcardReadSessionTrace_t current;
    uint32_t passStarted;
    uint32_t interruptStarted;
    uint32_t sessionInterruptStarted;
    uint32_t commandSpiStarted;
    uint32_t commandCrcStarted;
    uint32_t commandInterruptStarted;
    uint32_t waitStarted;
    uint32_t waitSpiStarted;
    sdcardSpiFinishTrace_t finishStarted;
    uint8_t waitKind;
    bool active : 1;
    bool sessionOpen : 1;
    bool pendingMultiple : 1;
    bool stopCompleted : 1;
    bool commandCarried : 1;
} sdcardReadStudy;

static uint32_t sdcard_readInterrupts(void)
{
    return sdcardSpi_interruptCount();
}

static bool sdcard_traceActive(void)
{
    return sdcardWriteStudy.active || sdcardReadStudy.active;
}

static void sdcard_traceCrc(uint32_t started)
{
    uint32_t elapsed = sdcardSpi_micros() - started;
    if (sdcardReadStudy.active) {
        sdcardReadStudy.trace.crcUs += elapsed;
        if (sdcardReadStudy.sessionOpen) {
            sdcardReadStudy.current.crcUs += elapsed;
        }
    } else {
        sdcardWriteStudy.trace.crcUs += elapsed;
    }
}

static void sdcard_traceNormalize(uint32_t started)
{
    if (sdcardReadStudy.active) {
        uint32_t elapsed = sdcardSpi_micros() - started;
        sdcardReadStudy.trace.normalizeUs += elapsed;
        // finalize includes normalization, so the benchmark subtracts it once
        // from other_us along with port normalization and 8-bit restoration.
        sdcardReadStudy.trace.finalizeUs += elapsed;
    }
}

static void sdcard_readWaitEnd(void)
{
    if (!sdcardReadStudy.active || sdcardReadStudy.waitKind == SDCARD_READ_WAIT_NONE) {
        return;
    }
    uint32_t wall = sdcardSpi_micros() - sdcardReadStudy.waitStarted;
    uint32_t spi = sdcardReadStudy.trace.spiUs - sdcardReadStudy.waitSpiStarted;
    sdcardReadStudy.trace.waitWallUs[sdcardReadStudy.waitKind] += wall;
    sdcardReadStudy.trace.waitSpiUs[sdcardReadStudy.waitKind] += spi;
    if (sdcardReadStudy.sessionOpen) {
        sdcardReadStudy.current.waitWallUs += wall;
        sdcardReadStudy.current.waitSpiUs += spi;
    }
    sdcardReadStudy.waitKind = SDCARD_READ_WAIT_NONE;
}

static void sdcard_readWaitBegin(uint8_t kind)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    sdcard_readWaitEnd();
    sdcardReadStudy.waitStarted = sdcardSpi_micros();
    sdcardReadStudy.waitSpiStarted = sdcardReadStudy.trace.spiUs;
    sdcardReadStudy.waitKind = kind;
}

static void sdcard_readStopReason(uint8_t reason)
{
    if (sdcardReadStudy.active && sdcardReadStudy.sessionOpen && !sdcardReadStudy.current.stopReason) {
        sdcardReadStudy.current.stopReason = reason;
    }
}

static void sdcard_readSessionEnd(bool successful)
{
    if (!sdcardReadStudy.active || !sdcardReadStudy.sessionOpen) {
        return;
    }
    sdcard_readWaitEnd();
    sdcardReadTrace_t *trace = &sdcardReadStudy.trace;
    sdcardReadSessionTrace_t *session = &sdcardReadStudy.current;
    session->interrupts = sdcard_readInterrupts() - sdcardReadStudy.sessionInterruptStarted;
    if (!session->end) {
        session->end = successful ? SDCARD_READ_SESSION_STOPPED : SDCARD_READ_SESSION_ABORTED;
    }
    if (!successful) {
        trace->abortedSessions++;
    }
    uint32_t blocks = session->confirmedBlocks;
    uint32_t bucket = blocks > SDCARD_READ_TRACE_EXACT_BLOCK_BINS ? SDCARD_READ_TRACE_EXACT_BLOCK_BINS + 1 : blocks;
    trace->blockHistogram[bucket]++;
    if (!trace->finishedSessions || blocks < trace->minimumBlocks) {
        trace->minimumBlocks = blocks;
    }
    if (blocks > trace->maximumBlocks) {
        trace->maximumBlocks = blocks;
    }
    trace->finishedSessions++;
    if (trace->sessionCount < SDCARD_READ_TRACE_SESSION_CAPACITY) {
        trace->sessions[trace->sessionCount++] = *session;
    } else {
        trace->droppedSessions++;
    }
    sdcardReadStudy.sessionOpen = false;
}

static void sdcard_readSessionBegin(uint32_t first, uint32_t hint, bool carried)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    if (sdcardReadStudy.sessionOpen) {
        sdcard_readSessionEnd(false);
    }
    memset(&sdcardReadStudy.current, 0, sizeof(sdcardReadStudy.current));
    sdcardReadStudy.current.firstBlock = first;
    sdcardReadStudy.current.plannedBlocks = hint;
    sdcardReadStudy.current.carried = carried;
    sdcardReadStudy.sessionInterruptStarted = sdcardReadStudy.commandInterruptStarted;
    sdcardReadStudy.current.spiUs = sdcardReadStudy.trace.spiUs - sdcardReadStudy.commandSpiStarted;
    sdcardReadStudy.current.crcUs = sdcardReadStudy.trace.crcUs - sdcardReadStudy.commandCrcStarted;
    sdcardReadStudy.sessionOpen = true;
    sdcardReadStudy.stopCompleted = false;
}

static void sdcard_readCommandAttempt(uint8_t command)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    if (command == SDCARD_COMMAND_READ_SINGLE_BLOCK) {
        sdcardReadStudy.trace.cmd17Attempts++;
    } else if (command == SDCARD_COMMAND_READ_MULTIPLE_BLOCK) {
        sdcardReadStudy.trace.cmd18Attempts++;
        sdcardReadStudy.commandCarried = false;
        sdcardReadStudy.commandSpiStarted = sdcardReadStudy.trace.spiUs;
        sdcardReadStudy.commandCrcStarted = sdcardReadStudy.trace.crcUs;
        sdcardReadStudy.commandInterruptStarted = sdcard_readInterrupts();
    } else if (command == SDCARD_COMMAND_STOP_TRANSMISSION) {
        sdcardReadStudy.trace.cmd12Attempts++;
    }
}

static void sdcard_readCommandResult(uint8_t command, uint8_t response)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    if (response) {
        if (command == SDCARD_COMMAND_STOP_TRANSMISSION) {
            sdcardReadStudy.trace.stopErrors++;
            sdcardReadStudy.current.end = SDCARD_READ_SESSION_STOP_ERROR;
        }
        return;
    }
    if (command == SDCARD_COMMAND_READ_SINGLE_BLOCK) {
        sdcardReadStudy.trace.cmd17Accepted++;
    } else if (command == SDCARD_COMMAND_READ_MULTIPLE_BLOCK) {
        sdcardReadStudy.trace.cmd18Accepted++;
        sdcard_readSessionBegin(sdcard.pendingOperation.blockIndex, sdcard.multiReadBlocksRemain, sdcardReadStudy.commandCarried);
    } else if (command == SDCARD_COMMAND_STOP_TRANSMISSION) {
        sdcardReadStudy.trace.cmd12Accepted++;
    }
}

static void sdcard_readQueued(void)
{
    if (sdcardReadStudy.active) {
        sdcardReadStudy.pendingMultiple = sdcard.multiRead || sdcard.multiReadBlocksRemain > 1;
    }
}

static void sdcard_readBlockChecked(bool successful)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    if (sdcardReadStudy.pendingMultiple) {
        sdcardReadStudy.trace.multipleReceived++;
        if (sdcardReadStudy.sessionOpen) {
            sdcardReadStudy.current.receivedBlocks++;
        }
    } else {
        sdcardReadStudy.trace.singleReceived++;
    }
    if (!successful) {
        sdcardReadStudy.trace.crcFailures++;
        sdcard_readStopReason(SDCARD_READ_STOP_CRC_ERROR);
        sdcardReadStudy.current.end = SDCARD_READ_SESSION_CRC_ERROR;
    }
}

static void sdcard_readCompleted(bool successful)
{
    if (!sdcardReadStudy.active || sdcard.writing) {
        return;
    }
    if (!successful && !sdcardReadStudy.stopCompleted &&
        (sdcard.state == SDCARD_STATE_STOP_READ_COMMAND || sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ) &&
        sdcardReadStudy.current.end != SDCARD_READ_SESSION_STOP_ERROR) {
        sdcardReadStudy.trace.stopErrors++;
        sdcardReadStudy.current.end = SDCARD_READ_SESSION_STOP_ERROR;
    }
    if (sdcard.pendingOperation.buffer) {
        if (!successful) {
            sdcardReadStudy.trace.failedBlocks++;
        } else if (sdcardReadStudy.pendingMultiple) {
            sdcardReadStudy.trace.multipleConfirmed++;
            if (sdcardReadStudy.sessionOpen) {
                sdcardReadStudy.current.confirmedBlocks++;
            }
        } else {
            sdcardReadStudy.trace.singleConfirmed++;
        }
    }
    if (sdcardReadStudy.sessionOpen && !sdcard.multiRead) {
        sdcard_readSessionEnd(successful);
    }
}

static void sdcard_readStopComplete(void)
{
    if (sdcardReadStudy.active) {
        sdcardReadStudy.trace.stopCompletions++;
        sdcardReadStudy.stopCompleted = true;
    }
}

void sdcard_readTraceBegin(void)
{
    sdcard_writeTraceEnd();
    memset(&sdcardReadStudy, 0, sizeof(sdcardReadStudy));
    sdcardReadStudy.passStarted = sdcardSpi_micros();
    sdcardReadStudy.interruptStarted = sdcard_readInterrupts();
    sdcardReadStudy.commandInterruptStarted = sdcardReadStudy.interruptStarted;
    sdcardReadStudy.finishStarted = *sdcardSpi_finishTrace();
    sdcardReadStudy.commandCarried = sdcard.state == SDCARD_STATE_READ_COMMAND &&
        sdcard.multiReadBlocksRemain > 1 && sdcardSpi_workspace()->commandPhase != 0;
    sdcardReadStudy.active = true;
    sdcard_readQueued();
    if (sdcard.multiRead) {
        sdcard_readSessionBegin(sdcard.pendingOperation.buffer ? sdcard.pendingOperation.blockIndex : sdcard.multiReadNextBlock,
            sdcard.multiReadBlocksRemain, true);
    }
    if (sdcard.state == SDCARD_STATE_READING) {
        sdcard_readWaitBegin(SDCARD_READ_WAIT_TOKEN);
    } else if (sdcard.state == SDCARD_STATE_STOPPING_MULTIPLE_BLOCK_READ) {
        sdcard_readWaitBegin(SDCARD_READ_WAIT_STOP);
    }
}

void sdcard_readTraceEnd(void)
{
    if (!sdcardReadStudy.active) {
        return;
    }
    sdcard_readWaitEnd();
    sdcardReadStudy.trace.interrupts = sdcard_readInterrupts() - sdcardReadStudy.interruptStarted;
    const sdcardSpiFinishTrace_t *finish = sdcardSpi_finishTrace();
    sdcardReadStudy.trace.normalizeUs += finish->normalizeUs - sdcardReadStudy.finishStarted.normalizeUs;
    sdcardReadStudy.trace.restoreUs = finish->restoreUs - sdcardReadStudy.finishStarted.restoreUs;
    sdcardReadStudy.trace.finalizeUs += finish->finalizeUs - sdcardReadStudy.finishStarted.finalizeUs;
    sdcardReadStudy.trace.hasOpenSession = sdcardReadStudy.sessionOpen;
    sdcardReadStudy.trace.openSession = sdcardReadStudy.current;
    if (sdcardReadStudy.sessionOpen) {
        sdcardReadStudy.trace.openSession.interrupts = sdcard_readInterrupts() - sdcardReadStudy.sessionInterruptStarted;
    }
    sdcardReadStudy.trace.elapsedUs = sdcardSpi_micros() - sdcardReadStudy.passStarted;
    sdcardReadStudy.active = false;
}

const sdcardReadTrace_t *sdcard_readTraceGet(void)
{
    return &sdcardReadStudy.trace;
}
#endif
