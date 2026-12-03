#define main unusedProtocolRegressionMain
#include "arduino_benchmark_backend.cpp"
#undef main
extern "C" bool benchmarkMetadataBoundary(bool failStop);

static void beginAsyncWrite(uint32_t first, uint32_t count)
{
    for (unsigned retry = 0; ; retry++) {
        assert(retry < 200000);
        sdcardOperationStatus_e result = sdcard_beginWriteBlocks(first, count);
        if (result == SDCARD_OPERATION_SUCCESS) {
            return;
        }
        assert(result == SDCARD_OPERATION_BUSY || result == SDCARD_OPERATION_IN_PROGRESS);
        sdcard_poll();
    }
}

static void checkReadPassTrace()
{
    uint8_t buffer[512];
    memset(buffer, 0x5A, sizeof(buffer));
    expectedBuffer = buffer;
    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_writeBlock(10, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    drain();
    assert(sdcard_writeBlock(11, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(2);
    drain();
    benchmarkWriteTraceEnd();
    uint32_t frozenWriteSpi = benchmarkWriteTraceGet()->spiUs;
    uint32_t frozenWriteCrc = benchmarkWriteTraceGet()->crcUs;
    benchmarkClock = UINT32_MAX - 64ULL;
    benchmarkTimestampStep = 1;
    asyncCompletions = UINT32_MAX - 1U;
    uint32_t interruptStarted = sdcardSpi_interruptCount();
    size_t printed = Serial.output.size();
    benchmarkReadTraceBegin();
    assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    for (uint32_t sector = 10; sector < 12; sector++) {
        assert(sdcard_readBlock(sector, buffer, completed, 123));
        pumpUntil(sector - 7);
    }
    drain();
    benchmarkReadTraceEnd();
    sdcardReadTrace_t first = *benchmarkReadTraceGet();
    assert(first.spiBytes >= 1024 && first.payloadUs > 0 && first.spiUs >= first.payloadUs);
    assert(first.crcUs > 0 && first.elapsedUs > 0 && first.elapsedUs < 1000000);
    assert(first.interrupts == sdcardSpi_interruptCount() - interruptStarted && first.interrupts > 0);
    assert(first.cmd18Attempts == 1 && first.cmd18Accepted == 1 && first.cmd12Accepted == 1);
    assert(first.stopCompletions == 1 && !first.stopErrors && !first.failedBlocks && !first.crcFailures);
    assert(first.multipleReceived == 2 && first.multipleConfirmed == 2 && first.finishedSessions == 1);
    assert(first.sessions[0].stopReason == SDCARD_READ_STOP_HINT_END && first.sessions[0].end == SDCARD_READ_SESSION_STOPPED);
    assert(first.normalizeUs && first.restoreUs && first.finalizeUs >= first.restoreUs + first.normalizeUs);
    assert(benchmarkWriteTraceGet()->spiUs == frozenWriteSpi && benchmarkWriteTraceGet()->crcUs == frozenWriteCrc);
    assert(Serial.output.size() == printed);
    benchmarkReadTraceEnd();
    assert(!memcmp(&first, benchmarkReadTraceGet(), sizeof(first)));
    benchmarkReadTraceBegin();
    assert(!benchmarkReadTraceGet()->spiUs && !benchmarkReadTraceGet()->crcUs && !benchmarkReadTraceGet()->interrupts);
    interruptStarted = sdcardSpi_interruptCount();
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(5);
    drain();
    benchmarkReadTraceEnd();
    sdcardReadTrace_t second = *benchmarkReadTraceGet();
    assert(second.spiBytes >= 512 && second.spiBytes < first.spiBytes && second.crcUs > 0);
    assert(second.interrupts == sdcardSpi_interruptCount() - interruptStarted && second.interrupts < first.interrupts);
    assert(second.cmd17Accepted == 1 && second.singleReceived == 1 && second.singleConfirmed == 1 && !second.finishedSessions);
    sdcard_poll();
    assert(!memcmp(&second, benchmarkReadTraceGet(), sizeof(second)));
    assert(Serial.output.size() == printed);
    benchmarkTimestampStep = 0;
    benchmarkEndCard();
}

static void checkReadSessionDetails()
{
    uint8_t buffer[512];
    expectedBuffer = buffer;
    for (unsigned reason = 0; reason < 4; reason++) {
        fresh();
        benchmarkReadTraceBegin();
        assert(sdcard_beginReadBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
        assert(sdcard_readBlock(10, buffer, completed, 123));
        pumpUntil(1);
        uint8_t expectedReason = SDCARD_READ_STOP_EXPLICIT;
        if (reason == 0) {
            assert(sdcard_endReadBlocks() == SDCARD_OPERATION_IN_PROGRESS);
        } else if (reason == 1) {
            expectedReason = SDCARD_READ_STOP_WRITE_SWITCH;
            assert(sdcard_writeBlock(50, buffer, completed, 123) == SDCARD_OPERATION_BUSY);
        } else if (reason == 2) {
            expectedReason = SDCARD_READ_STOP_NONCONTIGUOUS;
            assert(!sdcard_readBlock(50, buffer, completed, 123));
        } else {
            expectedReason = SDCARD_READ_STOP_RESET;
            sdcard_reset();
        }
        drain();
        benchmarkReadTraceEnd();
        const sdcardReadTrace_t *trace = benchmarkReadTraceGet();
        assert(trace->finishedSessions == 1 && trace->multipleConfirmed == 1 && !trace->failedBlocks);
        assert(trace->sessions[0].stopReason == expectedReason && trace->sessions[0].end == SDCARD_READ_SESSION_STOPPED);
    }
    fresh();
    benchmarkReadTraceBegin();
    assert(sdcard_beginReadBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(1);
    benchmarkReadTraceEnd();
    assert(benchmarkReadTraceGet()->hasOpenSession && !benchmarkReadTraceGet()->finishedSessions);
    benchmarkReadTraceBegin();
    assert(sdcard_readBlock(11, buffer, completed, 123));
    pumpUntil(2);
    assert(sdcard_endReadBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drain();
    benchmarkReadTraceEnd();
    const sdcardReadTrace_t *trace = benchmarkReadTraceGet();
    assert(trace->finishedSessions == 1 && trace->sessions[0].carried && trace->sessions[0].firstBlock == 11);
    assert(trace->multipleConfirmed == 1 && !trace->cmd18Attempts && trace->cmd12Accepted == 1);

    fresh();
    benchmarkReadTraceBegin();
    assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(1);
    assert(sdcard_readBlock(11, buffer, completed, 123));
    for (unsigned retry = 0; sdcard.state != SDCARD_STATE_STOP_READ_COMMAND; retry++) {
        assert(retry < 200000);
        sdcard_poll();
    }
    benchmarkReadTraceEnd();
    assert(benchmarkReadTraceGet()->multipleReceived == 2 && benchmarkReadTraceGet()->multipleConfirmed == 1);
    benchmarkReadTraceBegin();
    pumpUntil(2);
    drain();
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(!trace->multipleReceived && trace->multipleConfirmed == 1 && trace->sessions[0].carried);

    fresh();
    assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    for (unsigned retry = 0; ; retry++) {
        assert(retry < 200000);
        sdcard_poll();
        if (sdcard.state == SDCARD_STATE_READ_COMMAND && sdcardSpi_workspace()->commandPhase == 2 &&
            sdcardSpi_workspace()->pending) {
            break;
        }
    }
    benchmarkReadTraceBegin();
    pumpUntil(1);
    assert(sdcard_readBlock(11, buffer, completed, 123));
    pumpUntil(2);
    drain();
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(trace->sessions[0].carried && !trace->cmd18Attempts && trace->cmd18Accepted == 1);
    assert(trace->sessions[0].interrupts == trace->interrupts);

    fresh();
    benchmarkReadTraceBegin();
    mockCard.badReadCrc = true;
    assert(sdcard_beginReadBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(1);
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(trace->crcFailures == 1 && trace->failedBlocks == 1 && !trace->multipleConfirmed);
    assert(trace->stopCompletions == 1 && !trace->stopErrors && trace->abortedSessions == 1);
    assert(trace->sessions[0].end == SDCARD_READ_SESSION_CRC_ERROR);

    fresh();
    benchmarkReadTraceBegin();
    assert(sdcard_beginReadBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(1);
    mockCard.stopReadError = true;
    assert(sdcard_endReadBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    for (unsigned retry = 0; !benchmarkBackendFailed(); retry++) {
        assert(retry < 200000);
        sdcard_poll();
    }
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(trace->stopErrors == 1 && !trace->stopCompletions && trace->abortedSessions == 1);
    assert(trace->sessions[0].end == SDCARD_READ_SESSION_STOP_ERROR);

    fresh();
    benchmarkReadTraceBegin();
    assert(sdcard_beginReadBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(1);
    mockCard.stopReadBusy = true;
    assert(sdcard_endReadBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    for (unsigned retry = 0; !benchmarkBackendFailed(); retry++) {
        assert(retry < 200000);
        sdcard_poll();
    }
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(trace->stopErrors == 1 && trace->cmd12Accepted == 1 && !trace->stopCompletions);
    assert(trace->sessions[0].end == SDCARD_READ_SESSION_STOP_ERROR);

    fresh();
    benchmarkReadTraceBegin();
    for (unsigned session = 0; session < SDCARD_READ_TRACE_SESSION_CAPACITY + 2; session++) {
        assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
        for (unsigned block = 0; block < 2; block++) {
            assert(sdcard_readBlock(10 + block, buffer, completed, 123));
            pumpUntil(session * 2 + block + 1);
        }
        drain();
    }
    benchmarkReadTraceEnd();
    trace = benchmarkReadTraceGet();
    assert(trace->sessionCount == SDCARD_READ_TRACE_SESSION_CAPACITY && trace->droppedSessions == 2);
    assert(trace->finishedSessions == SDCARD_READ_TRACE_SESSION_CAPACITY + 2);
    assert(trace->blockHistogram[2] == trace->finishedSessions && trace->minimumBlocks == 2 && trace->maximumBlocks == 2);
    benchmarkEndCard();
    std::cout << "Read trace: sessions/stops, CRC vs stop failure, carry, bounded rows and complete histogram passed.\n";
}

static void checkFullSectorWrite()
{
    uint8_t buffer[512];
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        buffer[index] = static_cast<uint8_t>(index * 13 + 7);
    }
    expectedBuffer = buffer;
    fresh();
    assert(sdcard_writeBlock(10, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    for (unsigned retry = 0; asyncTransmit != buffer || !asyncCount; retry++) {
        assert(retry < 100 && !callbacks);
        sdcard_poll();
    }
    assert(asyncCount == sizeof(buffer) && !asyncReceive && sdcard.offset == 0);
    unsigned starts = asyncStarts;
    asyncStall = true;
    for (unsigned index = 0; index < 10; index++) {
        sdcard_poll();
        assert(!callbacks && sdcard.offset == 0 && !sdcard.checksum && asyncStarts == starts);
    }
    asyncStall = false;
    for (unsigned retry = 0; !sdcard.offset; retry++) {
        assert(retry < 100 && !callbacks);
        sdcard_poll();
    }
    assert(sdcard.offset == 256 && !callbacks && asyncStarts == starts);
    uint16_t checksum = 0;
    for (unsigned index = 0; index < 256; index++) {
        checksum = benchmarkDriverCrc16(checksum, buffer[index]);
    }
    assert(sdcard.checksum == checksum);
    sdcard_poll();
    assert(sdcard.offset == sizeof(buffer) && !callbacks && asyncStarts == starts);
    for (unsigned index = 256; index < sizeof(buffer); index++) {
        checksum = benchmarkDriverCrc16(checksum, buffer[index]);
    }
    assert(sdcard.checksum == checksum);
    pumpUntil(1);
    drain();
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        assert(buffer[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    benchmarkEndCard();
    std::cout << "SPI3-compatible write: one async 512-byte payload, bounded CRC polls, unchanged source and durable callback passed.\n";
}

static void checkSpiBusArbitration()
{
    uint8_t buffer[512];
    expectedBuffer = buffer;
    fresh();
    mockSpiBusy = true;
    unsigned starts = asyncStarts;
    unsigned acquisitions = mockSpiAcquisitions;
    size_t commands = mockCard.commands.size();
    assert(sdcard_readBlock(10, buffer, completed, 123));
    for (unsigned index = 0; index < 10; index++) {
        benchmarkClock += 500000;
        sdcard_poll();
        assert(!callbacks && !mockCard.selected && !asyncCount && asyncStarts == starts);
        assert(mockCard.commands.size() == commands && !benchmarkBackendFailed());
        assert(mockSpiAcquisitions == acquisitions);
    }
    mockSpiBusy = false;
    pumpUntil(1);
    drain();
    assert(lastBuffer == buffer);
    assert(mockSpiAcquisitions == acquisitions + 1 && mockCard.clock == 20000000);

    fresh();
    memset(buffer, 0x5A, sizeof(buffer));
    beginAsyncWrite(20, 2);
    assert(mockCard.selected && sdcard.multiWrite);
    mockSpiBusy = true;
    unsigned queries = mockSpiBusyQueries;
    acquisitions = mockSpiAcquisitions;
    for (unsigned index = 0; index < 2; index++) {
        assert(sdcard_writeBlock(20 + index, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
        pumpUntil(index + 1);
    }
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drain();
    assert(mockSpiBusyQueries == queries && !mockCard.selected);
    assert(mockSpiAcquisitions == acquisitions);
    mockSpiBusy = false;

    fresh();
    assert(sdcard_beginReadBlocks(20, 3) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(20, buffer, completed, 123));
    pumpUntil(1);
    assert(mockCard.selected && sdcard.multiRead);
    mockSpiBusy = true;
    queries = mockSpiBusyQueries;
    acquisitions = mockSpiAcquisitions;
    for (unsigned index = 1; index < 3; index++) {
        assert(sdcard_readBlock(20 + index, buffer, completed, 123));
        pumpUntil(index + 1);
    }
    drain();
    assert(mockSpiBusyQueries == queries && !mockCard.selected);
    assert(mockSpiAcquisitions == acquisitions);
    mockSpiBusy = false;

    benchmarkEndCard();
    mockCard = MockSpiCard{};
    callbacks = 0;
    mockSpiBusy = true;
    assert(benchmarkBeginCard());
    starts = asyncStarts;
    for (unsigned index = 0; index < 10; index++) {
        benchmarkClock += 500000;
        sdcard_poll();
        assert(!mockCard.selected && mockCard.commands.empty() && asyncStarts == starts);
        assert(!benchmarkBackendFailed() && !benchmarkCardReady());
    }
    mockSpiBusy = false;
    waitForInitialization(true);
    mockSpiBusy = true;
    starts = asyncStarts;
    assert(sdcard_readBlock(10, buffer, completed, 123));
    sdcard_poll();
    sdcard_reset();
    assert(!callbacks && !sdcard.pendingOperation.buffer && !mockCard.selected && asyncStarts == starts);
    assert(sdcard.state == SDCARD_STATE_READY);
    mockSpiBusy = false;
    benchmarkEndCard();
    std::cout << "SPI arbitration: queued read/init deferred beyond timeout; active CMD18/CMD25 and release clocks preserved.\n";
}

static void checkReadPollScheduling()
{
    uint8_t buffer[512];
    expectedBuffer = buffer;
    fresh();
    assert(sdcard_beginReadBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
    unsigned polls[3] = {};
    for (unsigned index = 0; index < 3; index++) {
        assert(sdcard_readBlock(10 + index, buffer, completed, 123));
        while (callbacks < index + 1) {
            assert(polls[index] < 100);
            assert(!asyncCount || mockCard.selected);
            sdcard_poll();
            polls[index]++;
        }
        assert(lastBuffer == buffer);
    }
    // Two token polls (idle/token), three delayed-RX completion polls and
    // a separate second CRC chunk. Token receipt must submit RX immediately;
    // CRC completion must consume both wire bytes without another poll.
    assert(polls[1] <= 6);
    assert(commandCount(18) == 1 && commandCount(12) == 1);
    drain();
    std::cout << "Read scheduling polls: first=" << polls[0] << ", middle=" << polls[1]
              << ", last=" << polls[2] << "; bounded RX/CRC and final CMD12 passed.\n";
    fresh();
    mockCard.noReadToken = true;
    assert(sdcard_readBlock(10, buffer, completed, 123));
    for (unsigned index = 0; index < 100; index++) {
        sdcard_poll();
        assert(!callbacks);
    }
    assert(sdcard.state == SDCARD_STATE_READING && !asyncCount && !sdcard.offset);
    benchmarkClock += 2000000;
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed());
    benchmarkEndCard();
}

int main()
{
    checkAsyncResetClocks();
    checkReadNormalizationAlignment();
    checkCrcTables();
    checkReadPassTrace();
    checkReadSessionDetails();
    checkFullSectorWrite();
    checkSpiBusArbitration();
    checkReadPollScheduling();
    uint8_t payload[512];
    memset(payload, 0x5A, sizeof(payload));
    expectedBuffer = payload;
    fresh();
    unsigned starts = asyncStarts;
    unsigned completions = asyncCompletions;
    assert(sdcard_writeBlock(8, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    assert(callbacks == 0 && asyncCompletions == completions);
    // A delayed interrupt cannot expose an RX result or deassert chip select.
    asyncStall = true;
    for (unsigned index = 0; index < 10; index++) {
        sdcard_poll();
        assert(callbacks == 0 && mockCard.selected && asyncCompletions == completions);
    }
    asyncStall = false;
    pumpUntil(1);
    drain();
    assert(asyncStarts > starts && lastBuffer == payload);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == 0x5A);
    }
    beginAsyncWrite(20, 2);
    for (uint32_t sector = 20; sector < 25; sector++) {
        assert(sdcard_writeBlock(sector, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
        pumpUntil(sector - 18);
        assert(mockCard.selected && sdcard.multiWrite);
    }
    assert(!sdcard.multiWriteBlocksRemain && commandCount(25) == 1);
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drain();
    assert(mockCard.stopTokens == 1 && !mockCard.selected);
    assert(sdcard_beginReadBlocks(20, 3) == SDCARD_OPERATION_SUCCESS);
    for (uint32_t sector = 20; sector < 23; sector++) {
        assert(sdcard_readBlock(sector, payload, completed, 123));
        pumpUntil(sector - 13);
        assert(lastBuffer == payload);
    }
    drain();
    assert(commandCount(18) == 1 && commandCount(12) == 1);

    fresh();
    mockCard.badReadCrc = true;
    assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, payload, completed, 123));
    pumpUntil(1);
    assert(!lastBuffer && commandCount(12) == 1 && benchmarkBackendFailed());

    // One complete sector is received, but at most 256 bytes enter the CRC
    // per poll. Neither an in-flight RX nor partial CRC can publish success.
    fresh();
    for (unsigned index = 0; index < sizeof(payload); index++) {
        mockCard.media[10 * sizeof(payload) + index] = static_cast<uint8_t>(index * 13 + 7);
    }
    assert(sdcard_readBlock(10, payload, completed, 123));
    for (unsigned retry = 0; ; retry++) {
        assert(retry < 200000 && !callbacks);
        sdcard_poll();
        if (sdcard.state == SDCARD_STATE_RECEIVING_READ && sdcard.offset == 0 &&
            sdcardSpi_workspace()->pending) {
            break;
        }
    }
    assert(asyncCount == sizeof(payload) && asyncReceive == payload && !asyncTransmit);
    starts = asyncStarts;
    asyncStall = true;
    for (unsigned index = 0; index < 10; index++) {
        sdcard_poll();
        assert(!callbacks && sdcard.offset == 0 && sdcard.checksum == 0);
        assert(mockCard.selected && asyncStarts == starts);
    }
    asyncStall = false;
    for (unsigned retry = 0; !sdcard.offset; retry++) {
        assert(retry < 100 && !callbacks);
        sdcard_poll();
    }
    assert(sdcard.offset == 256 && !sdcardSpi_workspace()->pending && !asyncCount);
    assert(!callbacks && sdcard.pendingOperation.buffer == payload);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        unsigned position = index < 256 ? index : (index ^ 1U);
        assert(payload[index] == static_cast<uint8_t>(position * 13 + 7));
    }
    uint16_t checksum = 0;
    for (unsigned index = 0; index < 256; index++) {
        checksum = benchmarkDriverCrc16(checksum, payload[index]);
    }
    assert(sdcard.checksum == checksum);
    sdcard_poll();
    assert(sdcard.offset == sizeof(payload) && asyncStarts == starts && callbacks == 1);
    for (unsigned index = 256; index < sizeof(payload); index++) {
        checksum = benchmarkDriverCrc16(checksum, payload[index]);
    }
    assert(sdcard.checksum == checksum);
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    pumpUntil(1);
    assert(lastBuffer == payload);

    // An RX failure still cannot proceed to the synchronous wire CRC bytes.
    fresh();
    assert(sdcard_readBlock(10, payload, completed, 123));
    for (unsigned retry = 0;
         sdcard.state != SDCARD_STATE_RECEIVING_READ || !sdcardSpi_workspace()->pending; retry++) {
        assert(retry < 200000 && !callbacks);
        sdcard_poll();
    }
    assert(asyncCount == sizeof(payload) && sdcard.offset == 0);
    asyncError = true;
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed());

    fresh();
    beginAsyncWrite(60, 2);
    assert(sdcard_writeBlock(60, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!sdcard_readBlock(60, payload, completed, 123));
    drain();
    assert(sdcard_readBlock(60, payload, completed, 123));
    pumpUntil(2);
    drain();
    assert(mockCard.stopTokens == 1 && commandCount(17) == 1);
    beginAsyncWrite(70, 2);
    assert(sdcard_writeBlock(70, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(3);
    assert(sdcard_writeBlock(80, payload, completed, 123) == SDCARD_OPERATION_BUSY);
    drain();
    assert(sdcard_writeBlock(80, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(4);
    drain();
    assert(mockCard.stopTokens == 2 && commandCount(24) == 1);

    fresh();
    assert(benchmarkMetadataBoundary(false));
    assert(mockCard.stopTokens == 1 && commandCount(24) == 1);
    drain();
    fresh();
    mockCard.statusError = true;
    assert(!benchmarkMetadataBoundary(true));
    assert(commandCount(24) == 0);

    fresh();
    assert(sdcard_writeBlock(30, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    asyncError = true;
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed() && !asyncCount);
    fresh();
    assert(sdcard_writeBlock(30, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    sdcard_poll();
    asyncStall = true;
    benchmarkClock += 2000000;
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed() && !asyncCount);
    // Reset releases all retained buffers without a retired-session callback.
    fresh();
    beginAsyncWrite(40, 2);
    assert(sdcard_writeBlock(40, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    sdcard_reset();
    assert(callbacks == 0 && !asyncCount && !sdcard.pendingOperation.buffer);
    drain();
    fresh(false, false);
    assert(benchmarkCardReady());
    benchmarkEndCard();
    mockCard = MockSpiCard{};
    mockCard.badCsdCrc = true;
    assert(benchmarkBeginCard());
    waitForInitialization(false);
    assert(!sdcard.pendingOperation.buffer && !sdcard.pendingOperation.callback);
    benchmarkEndCard();
    mockCard = MockSpiCard{};
    assert(benchmarkBeginCard());
    for (unsigned retry = 0; ; retry++) {
        assert(retry < 200000);
        sdcard_poll();
        if (sdcard.state == SDCARD_STATE_INITIALIZATION_RECEIVE_CSD && asyncCount) {
            break;
        }
    }
    sdcard_reset();
    assert(!sdcard.initialized && !sdcard.pendingOperation.buffer && !sdcard.pendingOperation.callback && !asyncCount);
    std::cout << "SPI interrupt continuation: delayed completion, buffer ownership, CRC, CMD18/25, barriers, errors, timeout, reset and SDSC passed.\n";
}
