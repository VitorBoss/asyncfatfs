// Private adapter diagnostics. All events run in the foreground; never print
// here or inspect/copy filesystem data. Entire storage disappears without DEBUG.
#ifdef AFATFS_DEBUG
static struct {
    sdioTrace_t pass;
    sdioSessionTrace_t current;
    sdioFailureTrace_t failure;
    sdioRequestTrace_t request;
    sdioHardwareTrace_t hardware;
    sdioHardwareTrace_t requestHardware;
    uint32_t requestHardwareUs;
    uint32_t lastHardwareSample;
    uint32_t passStarted;
    uint32_t sessionStarted;
    uint32_t sampled;
    uint32_t lastPoll;
    bool active : 1;
    bool open : 1;
    bool dataPhase : 1;
    bool requestActive : 1;
} study;

#include "AsyncFatFSSDIOProgress.inc"

static void traceSlowHardware(uint32_t now)
{
    if (study.current.slowSampleRecorded || now - study.sessionStarted < ASYNCFATFS_SDIO_SLOW_US || !device) {
        return;
    }
    auto *handle = device->getHandle();
    auto *instance = handle->Instance;
    uint32_t state = static_cast<uint32_t>(handle->State);
#if defined(HAL_MMC_MODULE_ENABLED)
    if (mmcMedia) {
        instance = device->getMMCHandle()->Instance;
        state = static_cast<uint32_t>(device->getMMCHandle()->State);
    }
#endif
    study.current.slowSampleRecorded = true;
    study.current.slowSampleUs = now - study.sessionStarted;
    study.current.slowHalState = state;
    if (initialized && instance) {
        study.current.slowStatus = instance->STA;
        study.current.slowDataRemaining = instance->DCOUNT;
    }
}

static void traceRequestSession(const sdioSessionTrace_t &entry)
{
    if (!study.requestActive) {
        return;
    }
#if ASYNCFATFS_SDIO_PEAK_CAPACITY > 0
    auto &request = study.request;
    if (request.sessionCount < ASYNCFATFS_SDIO_PEAK_CAPACITY) {
        request.sessions[request.sessionCount++] = entry;
        return;
    }
    unsigned smallest = 0;
    for (unsigned index = 1; index < request.sessionCount; index++) {
        if (request.sessions[index].elapsedUs < request.sessions[smallest].elapsedUs) {
            smallest = index;
        }
    }
    if (entry.elapsedUs > request.sessions[smallest].elapsedUs) {
        request.sessions[smallest] = entry;
    }
#else
    (void)entry;
#endif
    study.request.omittedSessions++;
}

static bool traceHardwareBusy()
{
    if (!device || !initialized) {
        return false;
    }
#if defined(HAL_MMC_MODULE_ENABLED)
    if (mmcMedia) {
        auto *handle = device->getMMCHandle();
        if (handle->State != HAL_MMC_STATE_READY) {
            return true;
        }
#if !SDIO_USE_IDMA
        return (handle->hdmarx && HAL_DMA_GetState(handle->hdmarx) == HAL_DMA_STATE_BUSY) ||
            (handle->hdmatx && HAL_DMA_GetState(handle->hdmatx) == HAL_DMA_STATE_BUSY);
#else
        return false;
#endif
    }
#endif
    auto *handle = device->getHandle();
    if (handle->State != HAL_SD_STATE_READY) {
        return true;
    }
#if !SDIO_USE_IDMA
    return (handle->hdmarx && HAL_DMA_GetState(handle->hdmarx) == HAL_DMA_STATE_BUSY) ||
        (handle->hdmatx && HAL_DMA_GetState(handle->hdmatx) == HAL_DMA_STATE_BUSY);
#else
    return false;
#endif
}

static void traceFailure(sdioTraceEnd_e reason, uint32_t address, uint32_t blocks, bool writeRequest)
{
    if (!device || study.failure.recorded) {
        return;
    }
    auto &failure = study.failure;
    failure = {};
    failure.recorded = true;
    failure.reason = static_cast<uint8_t>(reason);
    failure.firstBlock = address;
    failure.blocks = blocks;
    failure.writing = writeRequest;
    failure.error = device->getError();
    auto *instance = device->getHandle()->Instance;
    failure.halState = static_cast<uint32_t>(device->getHandle()->State);
#if defined(HAL_MMC_MODULE_ENABLED)
    if (mmcMedia) {
        instance = device->getMMCHandle()->Instance;
        failure.halState = static_cast<uint32_t>(device->getMMCHandle()->State);
    }
#endif
    // Initialization failure has already deinitialized the HAL/peripheral;
    // don't read stopped registers. The library log retains its earlier snapshot.
    if (initialized && instance) {
        failure.registersValid = true;
        failure.status = instance->STA;
        failure.clockControl = instance->CLKCR;
        failure.dataRemaining = instance->DCOUNT;
        failure.command = instance->CMD;
        failure.argument = instance->ARG;
        failure.response[0] = instance->RESP1;
        failure.response[1] = instance->RESP2;
        failure.response[2] = instance->RESP3;
        failure.response[3] = instance->RESP4;
    }
}

static void traceSample(uint32_t now)
{
    if (!study.active || !study.open) {
        return;
    }
    uint32_t elapsed = now - study.sampled;
    if (study.dataPhase) {
        study.current.dmaWaitUs += elapsed;
        study.pass.dmaWaitUs += elapsed;
    } else {
        study.current.cardWaitUs += elapsed;
        study.pass.cardWaitUs += elapsed;
    }
    study.sampled = now;
}

static void traceOpen(uint32_t address, uint32_t blocks, bool writeRequest, uint32_t began, bool carried)
{
    if (!study.active) {
        return;
    }
    study.current = {};
    study.current.firstBlock = address;
    study.current.plannedBlocks = blocks;
    study.current.command = writeRequest ? (blocks > 1 ? 25 : 24) : (blocks > 1 ? 18 : 17);
    study.current.carried = carried;
    study.current.ordinal = study.pass.finishedSessions;
    study.current.startedUs = began - study.passStarted;
    study.sessionStarted = began;
    study.sampled = began;
    study.lastPoll = began;
    study.dataPhase = traceHardwareBusy();
    study.current.dataReadyObserved = !study.dataPhase;
    study.open = true;
    if (carried) {
        study.pass.carriedSessions++;
        study.pass.submittedBlocks[writeRequest ? 1 : 0] += blocks;
    }
}

static void traceClose(sdioTraceEnd_e ending, bool sampleWait = true)
{
    if (!study.active || !study.open) {
        return;
    }
    uint32_t now = micros();
    if (sampleWait) {
        traceSample(now);
    }
    auto &entry = study.current;
    auto &pass = study.pass;
    unsigned direction = entry.command >= 24 ? 1 : 0;
    entry.elapsedUs = now - study.sessionStarted;
    entry.end = static_cast<uint8_t>(ending);
    entry.error = device ? device->getError() : 0;
    traceProgress(now, true);
    traceCopyIrqs(&study.hardware, true);
    if (ending == SDIO_TRACE_COMPLETE) {
        entry.confirmedBlocks = entry.plannedBlocks;
        pass.confirmedBlocks[direction] += entry.plannedBlocks;
    } else if (ending == SDIO_TRACE_ABORTED) {
        pass.abortedSessions++;
        pass.abortedBlocks[direction] += entry.plannedBlocks;
    } else {
        pass.failedBlocks[direction] += entry.plannedBlocks;
    }
    uint32_t blocks = entry.confirmedBlocks;
    unsigned bucket = blocks > SDIO_TRACE_EXACT_BLOCK_BINS ? SDIO_TRACE_EXACT_BLOCK_BINS + 1 : blocks;
    pass.blockHistogram[bucket]++;
    if (!pass.finishedSessions || blocks < pass.minimumBlocks) {
        pass.minimumBlocks = blocks;
    }
    if (blocks > pass.maximumBlocks) {
        pass.maximumBlocks = blocks;
    }
    pass.finishedSessions++;
    if (pass.finishedSessions == 1 || entry.elapsedUs > pass.slowestSession.elapsedUs) {
        pass.slowestSession = entry;
        pass.slowestHardware = study.hardware;
    }
    if (study.requestActive && (!study.requestHardware.recorded || entry.elapsedUs > study.requestHardwareUs)) {
        study.requestHardware = study.hardware;
        study.requestHardwareUs = entry.elapsedUs;
    }
    traceRequestSession(entry);
#if ASYNCFATFS_SDIO_TRACE_CAPACITY > 0
    if (pass.sessionCount < ASYNCFATFS_SDIO_TRACE_CAPACITY) {
        pass.sessions[pass.sessionCount++] = entry;
    } else
#endif
    {
        pass.droppedSessions++;
    }
    study.open = false;
}

static void traceSubmission(uint32_t address, uint32_t blocks, bool writeRequest, uint32_t began, bool accepted)
{
    if (!study.active) {
        return;
    }
    uint32_t now = micros();
    traceOpen(address, blocks, writeRequest, began, false);
    study.current.submitUs = now - began;
    study.pass.submitUs += study.current.submitUs;
    study.sampled = now;
    traceProgress(now, true);
    unsigned command = writeRequest ? (blocks > 1 ? 3 : 2) : (blocks > 1 ? 1 : 0);
    study.pass.attempts[command]++;
    if (accepted) {
        study.pass.accepted[command]++;
        study.pass.submittedBlocks[writeRequest ? 1 : 0] += blocks;
    } else {
        traceClose(SDIO_TRACE_START_ERROR, false);
    }
}

static void tracePoll(uint32_t began)
{
    if (!study.active || !study.open) {
        return;
    }
    uint32_t now = micros();
    uint32_t elapsed = now - began;
    uint32_t gap = began - study.lastPoll;
    if (gap > study.current.maximumPollGapUs) {
        study.current.maximumPollGapUs = gap;
    }
    if (elapsed > study.current.maximumPollUs) {
        study.current.maximumPollUs = elapsed;
    }
    study.lastPoll = now;
    study.current.pollUs += elapsed;
    study.pass.pollUs += elapsed;
    study.sampled = now;
    study.dataPhase = traceHardwareBusy();
    if (!study.dataPhase && !study.current.dataReadyObserved) {
        study.current.dataReadyObserved = true;
        study.current.dataReadyUs = now - study.sessionStarted;
    }
    traceSlowHardware(now);
    traceProgress(now, false);
}
#endif
