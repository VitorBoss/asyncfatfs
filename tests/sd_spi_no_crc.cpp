#define main unusedProtocolRegressionMain
#include "arduino_benchmark_backend.cpp"
#undef main
extern "C" bool benchmarkMetadataBoundary(bool failStop);

int main()
{
    checkAsyncResetClocks();
    checkReadNormalizationAlignment();
    static_assert(!SDCARD_USE_DATA_CRC, "Exercise the default CRC OFF profile.");
    uint8_t buffer[512];
    expectedBuffer = buffer;
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        buffer[index] = static_cast<uint8_t>(index * 13 + 7);
    }
    fresh();
    assert(sdcard_writeBlock(10, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1); // completed() requires programming to have finished.
    drain();
    assert(lastBuffer == buffer);
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        assert(buffer[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    // CRC bytes are consumed but ignored, and normalization still preserves data.
    mockCard.badReadCrc = true;
    assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(10, buffer, completed, 123));
    pumpUntil(2);
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        assert(buffer[index] == static_cast<uint8_t>(index * 13 + 7));
    }
    assert(sdcard_readBlock(11, buffer, completed, 123));
    pumpUntil(3);
    drain();
    assert(lastBuffer == buffer && commandCount(18) == 1 && commandCount(12) == 1);
    benchmarkEndCard();
    mockCard = MockSpiCard{};
    mockCard.badCsdCrc = true;
    assert(benchmarkBeginCard());
    waitForInitialization(true);
    fresh(false, false);
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(1);
    drain();
    fresh();
    mockSpiBusy = true;
    assert(sdcard_readBlock(1, buffer, completed, 123));
    for (unsigned poll = 0; poll < 10; poll++) {
        sdcard_poll();
        assert(!callbacks);
    }
    mockSpiBusy = false;
    pumpUntil(1);
    drain();
    assert(benchmarkMetadataBoundary(false));
    drain();
    fresh();
    mockCard.statusError = true;
    assert(!benchmarkMetadataBoundary(true));
    fresh();
    mockCard.rejectWrite = true;
    assert(sdcard_writeBlock(10, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed());
    for (unsigned fault = 0; fault < 2; fault++) {
        fresh();
        assert(sdcard_beginReadBlocks(10, 2) == SDCARD_OPERATION_SUCCESS);
        assert(sdcard_readBlock(10, buffer, completed, 123));
        pumpUntil(1);
        mockCard.noReadToken = fault == 0;
        mockCard.stopReadError = fault == 1;
        assert(sdcard_readBlock(11, buffer, completed, 123));
        pumpUntil(2);
        assert(!lastBuffer && benchmarkBackendFailed());
    }
    benchmarkEndCard();
    std::cout << "Default CRC OFF: dummy write CRC, ignored read/CSD CRC, byte order, durable callback, CMD18/25 metadata barriers, SDSC, arbitration and write rejection passed.\n";
}
