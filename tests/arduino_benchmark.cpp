#include "arduino_shim/Arduino.h"
#include <cassert>
#include <iostream>

extern "C" {
bool benchmarkFixtureBegin(void);
void benchmarkFixtureEnd(void);
void benchmarkFixtureFailure(bool corrupt, bool stall);
uint32_t benchmarkFixtureReads(void);
uint32_t benchmarkFixtureWrites(void);
}

uint64_t benchmarkClock;
BenchmarkSerial Serial;
#include "../examples/sd_benchmark/benchmark.cpp"

bool benchmarkBeginCard()
{
    return benchmarkFixtureBegin();
}
bool benchmarkCardReady()
{
    return true; // This filesystem-only fixture has no SD initialization protocol.
}
void benchmarkEndCard()
{
    benchmarkFixtureEnd();
}
bool benchmarkBackendFailed()
{
    return false;
}
#ifdef AFATFS_DEBUG
static sdcardWriteTrace_t fixtureWriteTrace;

void benchmarkWriteTraceBegin()
{
    fixtureWriteTrace = {};
}

void benchmarkWriteTraceEnd()
{
}

const sdcardWriteTrace_t *benchmarkWriteTraceGet()
{
    return &fixtureWriteTrace;
}

bool benchmarkWaitingForCard()
{
    return false; // This fixture has no SD protocol state machine.
}
#endif
uint32_t benchmarkSectorCount()
{
    return 80000;
}
uint32_t benchmarkReadSectors()
{
    return benchmarkFixtureReads();
}
uint32_t benchmarkWrittenSectors()
{
    return benchmarkFixtureWrites();
}

static int runCases()
{
    benchmarkSetup();
    runBenchmark();
    assert(Serial.output.find("Done.") != std::string::npos);
    Serial.output.clear();
    runBenchmark();
    assert(Serial.output.find("Done.") != std::string::npos);
    assert(afatfs_canPowerOff());
    for (unsigned fault = 0; fault < 2; fault++) {
        benchmarkFixtureFailure(fault == 0, fault == 1);
        Serial.output.clear();
        bool stopped = false;
        try {
            runBenchmark();
        } catch (const std::runtime_error &) {
            stopped = true;
        }
        assert(stopped);
        assert(Serial.output.find(fault == 0 ? "data check failed" : "timeout") != std::string::npos);
        assert(Serial.output.find("Done.") == std::string::npos);
    }
    std::cout << "Arduino benchmark: repeated passes, durable shutdown, interior corruption and timeout passed.\n";
    return 0;
}

int main()
{
    try {
        return runCases();
    } catch (const std::exception &error) {
        std::cerr << Serial.output << '\n' << error.what() << '\n';
        return 1;
    }
}
