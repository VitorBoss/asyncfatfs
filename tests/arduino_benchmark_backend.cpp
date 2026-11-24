#include "arduino_shim/Arduino.h"
#include "arduino_shim/SPI.h"
#include <cassert>
#include <iostream>

uint64_t benchmarkClock;
BenchmarkSerial Serial;
MockSpiCard mockCard;

void pinMode(uint32_t pin, unsigned mode)
{
    assert(pin == PC6 && mode == OUTPUT);
}

void digitalWrite(uint32_t pin, unsigned value)
{
    assert(pin == PC6);
    mockCard.selected = value == LOW;
    if (!mockCard.selected) {
        mockCard.packetBytes = 0;
        mockCard.response.clear();
        mockCard.receiving = false;
        if (!mockCard.writeSession) {
            mockCard.awaitingToken = false;
        }
    }
}

#include "../examples/sd_benchmark/sdcard_impl.h"
#include "arduino_shim/sdcard_port.h"

static unsigned callbacks;
static uint8_t *lastBuffer;
static uint8_t *expectedBuffer;

static void completed(sdcardBlockOperation_e operation, uint32_t blockIndex, uint8_t *buffer, uint32_t callbackData)
{
    assert(callbackData == 123);
    if (buffer) {
        assert(buffer == expectedBuffer);
        if (operation == SDCARD_BLOCK_OPERATION_WRITE) {
            assert(!mockCard.commit && !mockCard.busyBytes);
            assert(!memcmp(mockCard.media.data() + blockIndex * 512, buffer, 512));
        }
    }
    lastBuffer = buffer;
    callbacks++;
}

static void pumpUntil(unsigned target)
{
    for (unsigned poll = 0; callbacks < target; poll++) {
        assert(poll < 200000);
        sdcard_poll();
    }
}

static void drain()
{
    for (unsigned poll = 0; !sdcard_poll(); poll++) {
        assert(poll < 200000 && !benchmarkBackendFailed());
    }
}

static void waitForInitialization(bool successful)
{
    for (unsigned poll = 0; !benchmarkCardReady() && !benchmarkBackendFailed(); poll++) {
        assert(poll < 200000);
        sdcard_poll();
    }
    assert(benchmarkCardReady() == successful);
    assert(benchmarkBackendFailed() != successful);
}

static void fresh(bool versionTwo = true, bool highCapacity = true)
{
    benchmarkEndCard();
    mockCard = MockSpiCard{};
    mockCard.versionTwo = versionTwo;
    mockCard.highCapacity = highCapacity;
    callbacks = 0;
    lastBuffer = nullptr;
    assert(benchmarkBeginCard());
    assert(!benchmarkCardReady());
    waitForInitialization(true);
    assert(mockCard.mosi == PB15 && mockCard.miso == PB14 && mockCard.sck == PC7);
    assert(benchmarkSectorCount() == 1024);
}

static unsigned commandCount(unsigned code)
{
    unsigned count = 0;
    for (uint32_t packet : mockCard.commands) {
        if ((packet >> 24) == code) {
            count++;
        }
    }
    return count;
}

static void testReadStreams(uint8_t *buffer)
{
    for (unsigned mode = 0; mode < 3; mode++) {
        fresh(mode != 0, mode == 2);
        assert(sdcard_beginReadBlocks(1016, 8) == SDCARD_OPERATION_SUCCESS);
        assert(commandCount(18) == 0); // A session without a buffer does not start SPI data.
        for (unsigned index = 0; index < 8; index++) {
            memset(mockCard.media.data() + (1016 + index) * 512, index + 1, 512);
            assert(sdcard_readBlock(1016 + index, buffer, completed, 123));
            pumpUntil(index + 1);
            for (unsigned offset = 0; offset < 512; offset++) {
                assert(buffer[offset] == index + 1);
            }
        }
        assert(commandCount(18) == 1 && commandCount(17) == 0 && commandCount(12) == 1);
        assert(!mockCard.readSession && !mockCard.selected && !mockCard.busyBytes);
        assert(benchmarkReadSectors() == 8 && sdcard_endReadBlocks() == SDCARD_OPERATION_SUCCESS);
    }
    fresh();
    assert(sdcard_beginReadBlocks(1, 8) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(1);
    assert(!sdcard_readBlock(20, buffer, completed, 123));
    drain();
    assert(commandCount(12) == 1);
    assert(sdcard_readBlock(20, buffer, completed, 123));
    pumpUntil(2);
    assert(commandCount(17) == 1);

    fresh();
    assert(sdcard_beginReadBlocks(1, 8) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(1);
    assert(sdcard_writeBlock(20, buffer, completed, 123) == SDCARD_OPERATION_BUSY);
    drain();
    assert(sdcard_writeBlock(20, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(2);
    assert(commandCount(12) == 1 && mockCard.programmed == 1);

    for (unsigned stage = 0; stage < 4; stage++) {
        fresh();
        assert(sdcard_beginReadBlocks(1, 8) == SDCARD_OPERATION_SUCCESS);
        assert(sdcard_readBlock(1, buffer, completed, 123));
        for (unsigned poll = 0; poll < stage; poll++) {
            sdcard_poll();
        }
        sdcard_reset();
        assert(!callbacks && !mockCard.selected && !mockCard.readSession);
        assert(!mockCard.busyBytes && !benchmarkBackendFailed());
    }
    for (unsigned fault = 0; fault < 4; fault++) {
        fresh();
        assert(sdcard_beginReadBlocks(1, 2) == SDCARD_OPERATION_SUCCESS);
        assert(sdcard_readBlock(1, buffer, completed, 123));
        pumpUntil(1);
        mockCard.badReadCrc = fault == 0;
        mockCard.noReadToken = fault == 1;
        mockCard.stopReadError = fault == 2;
        mockCard.stopReadBusy = fault == 3;
        assert(sdcard_readBlock(2, buffer, completed, 123));
        pumpUntil(2);
        assert(!lastBuffer && benchmarkBackendFailed() && benchmarkReadSectors() == 1);
        assert(commandCount(12) == 1 && !mockCard.selected);
    }
}

int main()
{
    for (unsigned seed = 0; seed < 128; seed++) {
        for (unsigned value = 0; value <= UINT8_MAX; value++) {
            unsigned expected = seed;
            unsigned data = value;
            for (unsigned bit = 0; bit < 8; bit++) {
                bool feedback = ((data >> 7) ^ (expected >> 6)) & 1;
                expected = ((expected << 1) ^ (feedback ? 9U : 0U)) & 127;
                data <<= 1;
            }
            assert(benchmarkDriverCrc7(static_cast<uint8_t>(seed), static_cast<uint8_t>(value)) == expected);
        }
    }
    for (uint32_t seed = 0; seed <= UINT16_MAX; seed++) {
        for (unsigned value = 0; value <= UINT8_MAX; value++) {
            uint16_t expected = static_cast<uint16_t>(seed ^ (value << 8));
            for (unsigned bit = 0; bit < 8; bit++) {
                expected = static_cast<uint16_t>((expected & 0x8000) ? (expected * 2) ^ 0x1021 : expected * 2);
            }
            assert(benchmarkDriverCrc16(static_cast<uint16_t>(seed), static_cast<uint8_t>(value)) == expected);
        }
    }
    assert(MockSpiCard::checksum(reinterpret_cast<const uint8_t *>("123456789"), 9) == 0x31C3);
    fresh();
    uint8_t buffer[512];
    memset(buffer, 0x5A, sizeof(buffer));
    expectedBuffer = buffer;
    testReadStreams(buffer);
    fresh();
    memset(buffer, 0x5A, sizeof(buffer));
    assert(sdcard_beginWriteBlocks(1023, 2) == SDCARD_OPERATION_FAILURE);
    assert(sdcard_writeBlock(1, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    assert(!callbacks && !mockCard.programmed);
    assert(sdcard_endWriteBlocks() == SDCARD_OPERATION_BUSY);
    pumpUntil(1);
    assert(lastBuffer == buffer && benchmarkWrittenSectors() == 1);
    for (unsigned index = 0; index < sizeof(buffer); index++) {
        assert(buffer[index] == 0x5A);
    }
    assert(sdcard_beginReadBlocks(1, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_isReadBlockInSequence(1));
    memset(buffer, 0, sizeof(buffer));
    assert(sdcard_readBlock(1, buffer, completed, 123));
    assert(!sdcard_isReadBlockInSequence(1));
    pumpUntil(2);
    assert(lastBuffer == buffer && buffer[200] == 0x5A && benchmarkReadSectors() == 1);
    assert(sdcard_isReadBlockInSequence(2));
    assert(sdcard_endReadBlocks() == SDCARD_OPERATION_IN_PROGRESS);
    drain();
    assert(!mockCard.readSession && !mockCard.selected);

    assert(sdcard_beginWriteBlocks(4, 2) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(4, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(3);
    assert(sdcard_beginWriteBlocks(5, 1) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(5, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(4);
    drain();
    assert(mockCard.stopTokens == 1 && !mockCard.selected);
    assert(benchmarkWrittenSectors() == 3);

    assert(sdcard_beginWriteBlocks(10, 3) == SDCARD_OPERATION_SUCCESS);
    assert(sdcard_writeBlock(10, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(5);
    assert(sdcard_writeBlock(12, buffer, completed, 123) == SDCARD_OPERATION_BUSY);
    drain();
    assert(sdcard_writeBlock(12, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(6);
    assert(sdcard_beginWriteBlocks(15, 3) == SDCARD_OPERATION_SUCCESS);
    assert(!sdcard_readBlock(1, buffer, completed, 123));
    drain();
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(7);

    unsigned programmed = mockCard.programmed;
    assert(sdcard_writeBlock(20, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    sdcard_reset();
    assert(callbacks == 7 && programmed == mockCard.programmed);
    assert(sdcard_writeBlock(20, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    sdcard_poll();
    sdcard_reset();
    assert(callbacks == 7 && programmed + 1 == mockCard.programmed && !mockCard.commit);
    assert(sdcard_readBlock(1, buffer, completed, 123));
    sdcard_poll();
    sdcard_reset();
    assert(callbacks == 7 && !mockCard.selected && mockCard.response.empty());

    fresh(false, false);
    assert(sdcard_writeBlock(2, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!memcmp(mockCard.media.data() + 1024, buffer, 512));
    fresh(true, false);
    assert(sdcard_readBlock(2, buffer, completed, 123));
    pumpUntil(1);

    fresh();
    mockCard.badReadCrc = true;
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed() && !benchmarkReadSectors());
    fresh();
    mockCard.rejectWrite = true;
    assert(sdcard_writeBlock(1, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed() && !mockCard.programmed);
    fresh();
    mockCard.permanentBusy = true;
    assert(sdcard_writeBlock(1, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed() && !benchmarkWrittenSectors());
    fresh();
    mockCard.noReadToken = true;
    assert(sdcard_readBlock(1, buffer, completed, 123));
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed());
    fresh();
    mockCard.statusError = true;
    assert(sdcard_writeBlock(1, buffer, completed, 123) == SDCARD_OPERATION_IN_PROGRESS);
    pumpUntil(1);
    assert(!lastBuffer && benchmarkBackendFailed());

    benchmarkEndCard();
    mockCard = MockSpiCard{};
    mockCard.badEcho = true;
    assert(benchmarkBeginCard());
    waitForInitialization(false);
    mockCard = MockSpiCard{};
    mockCard.badCsdCrc = true;
    assert(benchmarkBeginCard());
    waitForInitialization(false);
    std::cout
        << "STM32 SPI: pins, SDHC/SDSC, CRC, CMD25/stop, delayed durable ACK, failures and cancellation passed.\n";
}
