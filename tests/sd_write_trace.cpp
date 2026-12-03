#define main unusedProtocolRegressionMain
#include "arduino_benchmark_backend.cpp"
#undef main
extern "C" bool benchmarkMetadataBoundary(bool failStop);

static void pollTraceUntil(unsigned target)
{
    for (unsigned retry = 0; callbacks < target; retry++) {
        assert(retry < 200000);
        benchmarkClock += 250;
        sdcard_poll();
    }
}

static void drainTrace()
{
    for (unsigned retry = 0; !sdcard_poll(); retry++) {
        assert(retry < 200000 && !benchmarkBackendFailed());
        benchmarkClock += 250;
    }
}

int main()
{
    checkCrcTables();
    uint8_t payload[512];
    memset(payload, 0x5A, sizeof(payload));
    expectedBuffer = payload;
    fresh();
    benchmarkClock = UINT32_MAX - 20ULL; // Exercise unsigned microsecond wrap.
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_beginWriteBlocks(10, 100) == SDCARD_OPERATION_SUCCESS); // Same live session, no command.
    assert(sdcard_writeBlock(10, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(1);
    assert(sdcard_writeBlock(11, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(2);
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drainTrace();

    assert(sdcard_beginWriteBlocks(20, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(20, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(3);
    assert(sdcard_writeBlock(21, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(4);
    assert(sdcard.multiWrite && !sdcard.multiWriteBlocksRemain);
    assert(sdcard_beginWriteBlocks(22, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(22, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(5);
    assert(sdcard_writeBlock(23, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(6);
    assert(sdcard_writeBlock(24, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(7);
    assert(commandCount(25) == 2 && mockCard.stopTokens == 1);
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drainTrace();
    assert(sdcard_writeBlock(30, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(8);

    assert(sdcard_beginWriteBlocks(40, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(40, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(9);
    assert(!sdcard_readBlock(60, payload, completed, 123));
    drainTrace();
    assert(sdcard_readBlock(60, payload, completed, 123));
    pollTraceUntil(10);
    assert(sdcard_beginWriteBlocks(70, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(70, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(11);
    assert(sdcard_writeBlock(72, payload, completed, 123) == SDCARD_OPERATION_BUSY);
    drainTrace();
    assert(sdcard_writeBlock(72, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(12);
    assert(sdcard_beginWriteBlocks(80, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(80, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(13);
    sdcard_reset();
    benchmarkWriteTraceEnd();
    const sdcardWriteTrace_t *trace = benchmarkWriteTraceGet();
    assert(trace->cmd25Attempts == 5 && trace->cmd25Attempts == commandCount(25));
    assert(trace->cmd25Accepted == 5 && trace->stopTokens == 5 && trace->stopCompletions == 5);
    assert(trace->stopTokens == mockCard.stopTokens && !trace->abortedSessions && !trace->failedBlocks);
    assert(trace->cmd25SentBlocks == 10 && trace->cmd25ConfirmedBlocks == 10);
    assert(trace->cmd24Attempts == 2 && trace->cmd24Attempts == commandCount(24));
    assert(trace->cmd24Accepted == 2 && trace->cmd24SentBlocks == 2 && trace->cmd24ConfirmedBlocks == 2);
    assert(trace->sessionCount == 5 && trace->finishedSessions == 5 && !trace->hasOpenSession);
    assert(trace->sessions[0].plannedBlocks == 4 && trace->sessions[0].confirmedBlocks == 2);
    assert(trace->sessions[0].stopReason == SDCARD_WRITE_STOP_EXPLICIT);
    assert(trace->sessions[1].stopReason == SDCARD_WRITE_STOP_EXPLICIT && trace->sessions[1].confirmedBlocks == 5);
    assert(trace->sessions[2].stopReason == SDCARD_WRITE_STOP_READ_SWITCH);
    assert(trace->sessions[3].stopReason == SDCARD_WRITE_STOP_NONCONTIGUOUS);
    assert(trace->sessions[4].stopReason == SDCARD_WRITE_STOP_RESET);
    assert(trace->minimumBlocks == 1 && trace->maximumBlocks == 5);
    assert(trace->blockHistogram[1] == 3 && trace->blockHistogram[2] == 1 && trace->blockHistogram[5] == 1);
    assert(trace->spiUs == trace->spiBytes); // Host SPI port advances one us per byte.
    assert(trace->writePayloadUs == 12 * 512 && trace->readPayloadUs == 512);
    for (unsigned phase = SDCARD_WRITE_WAIT_RESPONSE; phase < SDCARD_WRITE_WAIT_COUNT; phase++) {
        assert(trace->waitWallUs[phase] >= trace->waitSpiUs[phase]);
        if (phase <= SDCARD_WRITE_WAIT_STOP) {
            assert(trace->waitSpiUs[phase]);
        }
    }
    assert(trace->waitWallUs[SDCARD_WRITE_WAIT_PROGRAM] > trace->waitSpiUs[SDCARD_WRITE_WAIT_PROGRAM]);
    assert(trace->waitSpiUs[SDCARD_WRITE_WAIT_READ_TOKEN]);
    assert(trace->elapsedUs >= trace->spiUs && Serial.output.empty());

    fresh();
    assert(sdcard_beginWriteBlocks(100, 4) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(100, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(1);
    benchmarkWriteTraceBegin();
    assert(sdcard_writeBlock(101, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(2);
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drainTrace();
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(!trace->cmd25Attempts && !trace->cmd25Accepted && trace->sessionCount == 1);
    assert(trace->sessions[0].carried && trace->sessions[0].firstBlock == 101);
    assert(trace->sessions[0].sentBlocks == 1 && trace->sessions[0].confirmedBlocks == 1);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    mockCard.rejectWrite = true;
    assert(sdcard_writeBlock(10, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(1);
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->abortedSessions == 1 && trace->failedBlocks == 1);
    assert(trace->cmd25SentBlocks == 1 && !trace->cmd25ConfirmedBlocks);
    assert(trace->sessions[0].end == SDCARD_WRITE_SESSION_ABORTED);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(10, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(1);
    mockCard.statusError = true;
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    for (unsigned retry = 0; sdcard.state != SDCARD_STATE_NOT_PRESENT; retry++) {
        assert(retry < 200000);
        benchmarkClock += 250;
        sdcard_poll();
    }
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->stopTokens == 1 && trace->stopCompletions == 1);
    assert(trace->sessions[0].end == SDCARD_WRITE_SESSION_STATUS_ERROR && !trace->abortedSessions);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(10, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    for (unsigned retry = 0; sdcard.state != SDCARD_STATE_WAITING_FOR_WRITE; retry++) {
        assert(retry < 200000);
        sdcard_poll();
    }
    mockCard.permanentBusy = true;
    pollTraceUntil(1);
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->failedBlocks == 1 && trace->abortedSessions == 1 && !trace->cmd25ConfirmedBlocks);
    assert(trace->sessions[0].abortState == SDCARD_STATE_WAITING_FOR_WRITE);
    assert(trace->waitWallUs[SDCARD_WRITE_WAIT_PROGRAM] > 100000);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(10, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pollTraceUntil(1);
    benchmarkWriteTraceEnd();
    assert(benchmarkWriteTraceGet()->hasOpenSession);
    assert(benchmarkWriteTraceGet()->openSession.confirmedBlocks == 1);
    uint32_t frozenSpi = benchmarkWriteTraceGet()->spiUs;
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drainTrace();
    assert(benchmarkWriteTraceGet()->spiUs == frozenSpi);
    uint32_t frozenElapsed = benchmarkWriteTraceGet()->elapsedUs;
    benchmarkWriteTraceEnd();
    assert(benchmarkWriteTraceGet()->elapsedUs == frozenElapsed);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginReadBlocks(30, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(30, payload, completed, 123));
    pollTraceUntil(1);
    assert(sdcard_readBlock(31, payload, completed, 123));
    pollTraceUntil(2);
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->readPayloadUs == 1024 && !trace->cmd25Attempts && !trace->cmd24Attempts);
    assert(trace->waitSpiUs[SDCARD_WRITE_WAIT_READ_TOKEN] && trace->waitSpiUs[SDCARD_WRITE_WAIT_READ_STOP]);

    fresh();
    benchmarkWriteTraceBegin();
    assert(sdcard_beginWriteBlocks(10, 20) == SDCARD_OPERATION_SUCCESS);
    for (unsigned block = 10; block < 30; block++) {
        assert(sdcard_writeBlock(block, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
        pollTraceUntil(block - 9);
    }
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drainTrace();
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->cmd25ConfirmedBlocks == 20 && trace->sessionCount == 1);
    assert(trace->blockHistogram[SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS + 1] == 1);

    fresh();
    benchmarkWriteTraceBegin();
    for (unsigned index = 0; index < SDCARD_WRITE_TRACE_SESSION_CAPACITY + 3; index++) {
        assert(sdcard_beginWriteBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
        assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
        drainTrace();
    }
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->sessionCount == SDCARD_WRITE_TRACE_SESSION_CAPACITY && trace->droppedSessions == 3);
    assert(trace->finishedSessions == SDCARD_WRITE_TRACE_SESSION_CAPACITY + 3);
    assert(trace->blockHistogram[0] == SDCARD_WRITE_TRACE_SESSION_CAPACITY + 3);

    std::vector<uint32_t> referenceCommands;
    for (unsigned enabled = 0; enabled < 2; enabled++) {
        fresh();
        memset(payload, 0xC3, sizeof(payload));
        if (enabled) {
            benchmarkWriteTraceBegin();
        }
        assert(sdcard_beginWriteBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
        for (unsigned block = 10; block < 13; block++) {
            assert(sdcard_writeBlock(block, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
            pollTraceUntil(block - 9);
        }
        assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_IN_PROGRESS);
        drainTrace();
        assert(sdcard_writeBlock(20, payload, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
        pollTraceUntil(4);
        if (enabled) {
            benchmarkWriteTraceEnd();
            assert(mockCard.commands == referenceCommands);
        } else {
            referenceCommands = mockCard.commands;
        }
        assert(mockCard.programmed == 4 && !memcmp(mockCard.media.data() + 20 * 512, payload, 512));
    }
    fresh();
    benchmarkWriteTraceBegin();
    assert(benchmarkMetadataBoundary(false));
    benchmarkWriteTraceEnd();
    trace = benchmarkWriteTraceGet();
    assert(trace->cmd25Accepted == 1 && trace->stopTokens == 1 && trace->stopCompletions == 1);
    assert(trace->cmd25ConfirmedBlocks == 2 && trace->cmd24ConfirmedBlocks == 1);
    assert(mockCard.programmed == 3 && mockCard.media[102 * 512] == 0xE2);
    fresh();
    mockCard.statusError = true;
    benchmarkWriteTraceBegin();
    assert(!benchmarkMetadataBoundary(true));
    benchmarkWriteTraceEnd();
    assert(mockCard.programmed == 2 && !commandCount(24));
    assert(benchmarkWriteTraceGet()->sessions[0].end == SDCARD_WRITE_SESSION_STATUS_ERROR);
    std::cout << "Write SPI trace: physical commands/stops, reuse, block ACKs, causes, timings/wrap, carry, abort, freeze and overflow passed.\n";
    return 0;
}
