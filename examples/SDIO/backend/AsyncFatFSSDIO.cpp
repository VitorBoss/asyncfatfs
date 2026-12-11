#include "AsyncFatFSSDIO.h"

#ifndef ASYNCFATFS_SDIO_TIMEOUT_MS
#define ASYNCFATFS_SDIO_TIMEOUT_MS 1000U
#endif
// Keep CMD25 open across contiguous write batches; CMD12 is sent only before a
// non-contiguous write, any read, sdcard_endWriteBlocks() (sync/close/shutdown
// barriers) or teardown. Each batch still completes only after DATAEND, i.e.
// after the card released busy for its last block. Set to 0 to restore one
// CMD25/CMD12 pair per batch. Unsupported on MMC and on internal-DMA SDMMC.
#ifndef ASYNCFATFS_SDIO_WRITE_STREAM
#define ASYNCFATFS_SDIO_WRITE_STREAM 1
#endif
static_assert(ASYNCFATFS_SDIO_MAX_BLOCKS >= 1 && ASYNCFATFS_SDIO_MAX_BLOCKS <= 511,
    "DMA window must contain 1..511 sectors (external DMA NDTR limit)");

namespace {
SDIOClass *device;
uint32_t capacity;
uint32_t reads;
uint32_t writes;
uint32_t multiReads;
uint32_t multiWrites;
uint32_t streamStarts;
uint32_t started;
uint32_t submitted;
uint32_t sector;
uint32_t token;
uint32_t requestCount;
uint32_t completedCount;
uint32_t dmaCount;
uint32_t readNext;
uint32_t readRemaining;
// Only ownership descriptors. DMA operates directly on the filesystem cache.
uint8_t *destinations[ASYNCFATFS_SDIO_MAX_BLOCKS];
sdcard_operationCompleteCallback_c completion;
sdcard_profilerCallback_c profiler;
bool initialized;
bool fault;
bool pending;
bool writing;
bool mmcMedia;
bool restart;
bool streaming;

#include "AsyncFatFSSDIOTrace.inc"

bool initialize()
{
    initialized = mmcMedia ? device->beginMMC(true) : device->begin(true);
    fault = !initialized;
#ifdef AFATFS_DEBUG
    if (fault) {
        traceFailure(SDIO_TRACE_OPEN, 0, 0, false);
    }
#endif
    if (initialized) {
#if defined(HAL_MMC_MODULE_ENABLED)
        capacity = mmcMedia ? device->getMMCHandle()->MmcCard.LogBlockNbr : device->getHandle()->SdCard.LogBlockNbr;
#else
        capacity = device->getHandle()->SdCard.LogBlockNbr;
#endif
    }
    return initialized;
}

bool streamCapable()
{
#if ASYNCFATFS_SDIO_WRITE_STREAM && !SDIO_USE_IDMA
    return !mmcMedia;
#else
    return false;
#endif
}

// Close any open write stream before an operation that cannot continue it.
// Returns SUCCESS when closed, BUSY while CMD12 programming is pending.
sdcardOperationStatus_e closeStream()
{
    if (!device || !initialized) {
        return SDCARD_OPERATION_SUCCESS;
    }
    if (!device->stopStream()) {
        return SDCARD_OPERATION_BUSY;
    }
    if (device->getError() != 0) {
#ifdef AFATFS_DEBUG
        traceFailure(SDIO_TRACE_IO_ERROR, sector, 0, true);
#endif
        device->end();
        initialized = false;
        fault = true;
        readRemaining = 0;
        return SDCARD_OPERATION_FAILURE;
    }
    return SDCARD_OPERATION_SUCCESS;
}

bool validRange(uint32_t blockIndex, uint32_t blockCount)
{
    return blockCount && blockIndex < capacity && blockCount <= capacity - blockIndex;
}

bool startSegment()
{
    // HAL DMA needs consecutive card sectors AND consecutive buffer addresses.
    dmaCount = 1;
    while (completedCount + dmaCount < requestCount &&
        reinterpret_cast<uintptr_t>(destinations[completedCount + dmaCount]) ==
            reinterpret_cast<uintptr_t>(destinations[completedCount]) + dmaCount * 512U) {
        dmaCount++;
    }
    started = micros();
#ifdef AFATFS_DEBUG
    traceArmHardware(started, writing, dmaCount * 512U);
#endif
    bool accepted;
    streaming = writing && streamCapable();
    if (streaming) {
        uint32_t next;
        bool open = device->streamNext(next);
        accepted = device->writeStream(destinations[completedCount], sector + completedCount, dmaCount);
        if (accepted && !open) {
            streamStarts++;
        }
    } else {
        accepted = writing ? device->write(destinations[completedCount], sector + completedCount, dmaCount) :
            device->read(destinations[completedCount], sector + completedCount, dmaCount);
    }
#ifdef AFATFS_DEBUG
    traceSubmission(sector + completedCount, dmaCount, writing, started, accepted);
    if (!accepted) {
        traceFailure(SDIO_TRACE_START_ERROR, sector + completedCount, dmaCount, writing);
    }
#endif
    if (accepted && dmaCount > 1) {
        if (writing) {
            multiWrites++;
        } else {
            multiReads++;
        }
    }
    return accepted;
}

sdcardOperationStatus_e submit(uint32_t blockIndex, uint8_t *const buffers[], uint32_t blockCount,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData, bool writeRequest)
{
    if (pending || restart) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!initialized || fault || !buffers || blockCount > ASYNCFATFS_SDIO_MAX_BLOCKS ||
        !validRange(blockIndex, blockCount)) {
        return SDCARD_OPERATION_FAILURE;
    }
    for (uint32_t index = 0; index < blockCount; index++) {
        if (!buffers[index] || (reinterpret_cast<uintptr_t>(buffers[index]) & 3U)) {
            return SDCARD_OPERATION_FAILURE;
        }
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
        if (reinterpret_cast<uintptr_t>(buffers[index]) & 31U) {
            return SDCARD_OPERATION_FAILURE;
        }
#endif
        destinations[index] = buffers[index];
    }
    uint32_t next;
    bool contiguous = writeRequest && streamCapable() && device->streamNext(next) && next == blockIndex;
    if (!contiguous) {
        sdcardOperationStatus_e closed = closeStream();
        if (closed != SDCARD_OPERATION_SUCCESS) {
            return closed;
        }
    }
    if (writeRequest || blockIndex != readNext || blockCount > readRemaining) {
        readRemaining = 0;
    }
    sector = blockIndex;
    token = callbackData;
    requestCount = blockCount;
    completedCount = 0;
    completion = callback;
    writing = writeRequest;
    submitted = micros();
    if (!startSegment()) {
        fault = true;
        readRemaining = 0;
        return SDCARD_OPERATION_FAILURE;
    }
    pending = true;
    return SDCARD_OPERATION_IN_PROGRESS;
}
}

bool AsyncFatFSSDIO::begin(SDIOClass &card, bool mmc)
{
    end();
#ifdef AFATFS_DEBUG
    study = {};
#endif
    device = &card;
    mmcMedia = mmc;
    capacity = 0;
    reads = 0;
    writes = 0;
    multiReads = 0;
    multiWrites = 0;
    streamStarts = 0;
    restart = false;
    streaming = false;
    return initialize();
}

void AsyncFatFSSDIO::end()
{
#ifdef AFATFS_DEBUG
    traceClose(SDIO_TRACE_ABORTED);
    sdcard_sdioTraceEnd();
#endif
    if (device) {
        device->end(); // Abort DMA synchronously before releasing any buffer.
    }
    device = nullptr;
    initialized = false;
    pending = false;
    restart = false;
    completion = nullptr;
    readRemaining = 0;
}

bool AsyncFatFSSDIO::ready() { return initialized && !fault && !pending && !restart; }
bool AsyncFatFSSDIO::failed() { return fault; }
uint32_t AsyncFatFSSDIO::sectorCount() { return capacity; }
uint32_t AsyncFatFSSDIO::readCount() { return reads; }
uint32_t AsyncFatFSSDIO::writeCount() { return writes; }
uint32_t AsyncFatFSSDIO::multiReadCount() { return multiReads; }
uint32_t AsyncFatFSSDIO::multiWriteCount() { return multiWrites; }
uint32_t AsyncFatFSSDIO::writeStreamCount() { return streamStarts; }

extern "C" void sdcard_reset(void)
{
#ifdef AFATFS_DEBUG
    traceClose(SDIO_TRACE_ABORTED);
#endif
    // Reset performs no new I/O and never touches retired filesystem buffers.
    uint32_t next;
    if (device && (pending || device->streamNext(next))) {
        device->end(); // Also aborts an idle open CMD25; the card is reinitialized.
        initialized = false;
        restart = !fault;
    }
    pending = false;
    completion = nullptr;
    readRemaining = 0;
}

extern "C" bool sdcard_poll(void)
{
    if (restart && device) {
        restart = false;
        initialize();
    }
    if (!initialized || fault) {
        return false;
    }
    if (!pending) {
        return true;
    }
#ifdef AFATFS_DEBUG
    uint32_t pollBegan = micros();
    traceSample(pollBegan);
#endif
    bool busy = streaming ? device->isStreamBusy() : device->isBusy();
#ifdef AFATFS_DEBUG
    tracePoll(pollBegan);
#endif
    if (busy && static_cast<uint32_t>(micros() - started) / 1000U < ASYNCFATFS_SDIO_TIMEOUT_MS) {
        return false;
    }
    bool success = !busy && device->getError() == 0;
#ifdef AFATFS_DEBUG
    traceClose(success ? SDIO_TRACE_COMPLETE : (busy ? SDIO_TRACE_TIMEOUT : SDIO_TRACE_IO_ERROR), false);
    if (!success) {
        traceFailure(busy ? SDIO_TRACE_TIMEOUT : SDIO_TRACE_IO_ERROR, sector + completedCount, dmaCount, writing);
    }
#endif
    if (success) {
        if (writing) {
            writes += dmaCount;
        } else {
            reads += dmaCount;
        }
        completedCount += dmaCount;
        if (completedCount < requestCount) {
            if (startSegment()) {
                return false;
            }
            success = false;
        }
    }
    if (!success) {
        device->end(); // No failed or partial batch is acknowledged as valid.
        initialized = false;
        fault = true;
        readRemaining = 0;
    } else if (!writing && readRemaining) {
        readNext += requestCount;
        readRemaining -= requestCount;
    }
    // Callbacks may reset/reenter; keep the original tokens and pointers on the
    // stack. No callback is delivered until all segments/card programming end.
    uint8_t *buffers[ASYNCFATFS_SDIO_MAX_BLOCKS];
    uint32_t count = requestCount;
    for (uint32_t index = 0; index < count; index++) {
        buffers[index] = success ? destinations[index] : nullptr;
    }
    auto callback = completion;
    auto profileCallback = profiler;
    auto operation = writing ? SDCARD_BLOCK_OPERATION_WRITE : SDCARD_BLOCK_OPERATION_READ;
    uint32_t blockIndex = sector;
    uint32_t callbackData = token;
    uint32_t duration = micros() - submitted;
    pending = false;
    completion = nullptr;
    for (uint32_t index = 0; index < count; index++) {
        if (profileCallback) {
            profileCallback(operation, blockIndex + index, duration);
        }
        if (callback) {
            callback(operation, blockIndex + index, buffers[index], callbackData);
        }
    }
    return AsyncFatFSSDIO::ready();
}

extern "C" sdcardOperationStatus_e sdcard_readBlocks(uint32_t blockIndex, uint8_t *const buffers[], uint32_t blockCount,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return submit(blockIndex, buffers, blockCount, callback, callbackData, false);
}
extern "C" sdcardOperationStatus_e sdcard_writeBlocks(uint32_t blockIndex, uint8_t *const buffers[], uint32_t blockCount,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return submit(blockIndex, buffers, blockCount, callback, callbackData, true);
}
extern "C" bool sdcard_readBlock(uint32_t blockIndex, uint8_t *buffer,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return sdcard_readBlocks(blockIndex, &buffer, 1, callback, callbackData) == SDCARD_OPERATION_IN_PROGRESS;
}
extern "C" sdcardOperationStatus_e sdcard_writeBlock(uint32_t blockIndex, uint8_t *buffer,
    sdcard_operationCompleteCallback_c callback, uint32_t callbackData)
{
    return sdcard_writeBlocks(blockIndex, &buffer, 1, callback, callbackData);
}
extern "C" sdcardOperationStatus_e sdcard_beginWriteBlocks(uint32_t blockIndex, uint32_t blockCount)
{
    if (pending || restart) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!AsyncFatFSSDIO::ready() || !validRange(blockIndex, blockCount)) {
        return SDCARD_OPERATION_FAILURE;
    }
    readRemaining = 0;
    return SDCARD_OPERATION_SUCCESS;
}
extern "C" sdcardOperationStatus_e sdcard_endWriteBlocks(void)
{
    if (pending || restart) {
        return SDCARD_OPERATION_BUSY;
    }
    return closeStream(); // Sync/close/shutdown barrier: CMD12 and wait for programming.
}
extern "C" sdcardOperationStatus_e sdcard_beginReadBlocks(uint32_t blockIndex, uint32_t blockCount)
{
    if (pending || restart) {
        return SDCARD_OPERATION_BUSY;
    }
    if (!AsyncFatFSSDIO::ready() || !validRange(blockIndex, blockCount)) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (readRemaining && blockIndex == readNext) {
        return SDCARD_OPERATION_SUCCESS; // Do not extend an existing session.
    }
    readNext = blockIndex;
    readRemaining = blockCount;
    return SDCARD_OPERATION_SUCCESS;
}
extern "C" sdcardOperationStatus_e sdcard_endReadBlocks(void)
{
    if (pending) {
        return SDCARD_OPERATION_BUSY;
    }
    readRemaining = 0;
    return SDCARD_OPERATION_SUCCESS;
}
extern "C" bool sdcard_isReadBlockInSequence(uint32_t blockIndex)
{
    return AsyncFatFSSDIO::ready() && readRemaining && blockIndex == readNext;
}
extern "C" void sdcard_setProfilerCallback(sdcard_profilerCallback_c callback) { profiler = callback; }

#ifdef AFATFS_DEBUG
extern "C" void sdcard_sdioTraceBegin(bool writePass)
{
    study.pass = {};
    study.current = {};
    study.open = false;
    study.requestActive = false;
    study.active = true;
    study.pass.writePass = writePass;
    study.passStarted = micros();
    if (pending) {
        traceArmHardware(study.passStarted, writing, dmaCount * 512U);
        traceOpen(sector + completedCount, dmaCount, writing, study.passStarted, true);
        traceProgress(study.passStarted, true);
    }
}
extern "C" void sdcard_sdioTraceEnd(void)
{
    if (!study.active) {
        return;
    }
    uint32_t now = micros();
    traceSample(now);
    study.pass.elapsedUs = now - study.passStarted;
    study.pass.hasOpenSession = study.open;
    if (study.open) {
        study.current.elapsedUs = now - study.sessionStarted;
        study.pass.openSession = study.current;
        traceProgress(now, true);
    }
    uint32_t previous = traceLockIrqs();
    hardwareIrqs.active = false;
    traceUnlockIrqs(previous);
    study.active = false;
    study.open = false;
    study.requestActive = false;
}
extern "C" void sdcard_sdioTraceRequestBegin(uint32_t index, uint32_t offset)
{
    if (!study.active || !study.pass.writePass) {
        return;
    }
    uint32_t now = micros();
    traceSample(now);
    study.request = {};
    study.requestHardware = {};
    study.requestHardwareUs = 0;
    auto &request = study.request;
    request.index = index;
    request.offset = offset;
    request.startedUs = now - study.passStarted;
    request.submitUs = study.pass.submitUs;
    request.dmaWaitUs = study.pass.dmaWaitUs;
    request.cardWaitUs = study.pass.cardWaitUs;
    request.pollUs = study.pass.pollUs;
    request.completedSessions = study.pass.finishedSessions;
    request.openAtStart = study.open;
    study.requestActive = true;
}
extern "C" void sdcard_sdioTraceRequestEnd(uint32_t elapsedUs, bool retain)
{
    if (!study.active || !study.requestActive) {
        return;
    }
    uint32_t now = micros();
    traceSample(now);
    auto &request = study.request;
    request.elapsedUs = elapsedUs;
    request.windowUs = (now - study.passStarted) - request.startedUs;
    request.submitUs = study.pass.submitUs - request.submitUs;
    request.dmaWaitUs = study.pass.dmaWaitUs - request.dmaWaitUs;
    request.cardWaitUs = study.pass.cardWaitUs - request.cardWaitUs;
    request.pollUs = study.pass.pollUs - request.pollUs;
    request.completedSessions = study.pass.finishedSessions - request.completedSessions;
    request.recorded = true;
    request.openAtEnd = study.open;
    if (study.open) {
        request.openSession = study.current;
        request.openSession.elapsedUs = now - study.sessionStarted;
    }
    if (retain) {
        study.pass.peakRequest = request;
        study.pass.peakHardware = study.requestHardware;
        if (study.open && (!study.requestHardware.recorded || now - study.sessionStarted > study.requestHardwareUs)) {
            traceProgress(now, true);
            study.pass.peakHardware = study.hardware;
            traceCopyIrqs(&study.pass.peakHardware, false);
        }
    }
    study.requestActive = false;
}
extern "C" const sdioTrace_t *sdcard_sdioTraceGet(void) { return &study.pass; }
extern "C" const sdioFailureTrace_t *sdcard_sdioFailureGet(void) { return &study.failure; }
extern "C" bool sdcard_sdioIsWaitingForCard(void) { return pending; }
extern "C" void sd_debug_irq_event(const void *instance, uint8_t kind, const sd_debug_snapshot_t *snapshot)
{
    traceHardwareIrq(instance, kind, snapshot);
}
#endif
