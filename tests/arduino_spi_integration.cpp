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
#include "../examples/sd_benchmark/benchmark.cpp"

static void checkWriteDiagnostics()
{
#ifdef AFATFS_DEBUG
    if (BENCH_DIAGNOSTIC_OFFSET >= transferBytes) {
        assert(Serial.output.find("Write diagnostic: 3 MiB is outside this pass") != std::string::npos);
        return;
    }
    size_t cursor = 0;
    unsigned reports = 0;
    while ((cursor = Serial.output.find("Write diagnostic: index=", cursor)) != std::string::npos) {
        size_t end = Serial.output.find('\n', cursor);
        std::string line = Serial.output.substr(cursor, end - cursor);
        auto field = [&line](const char *name) {
            size_t position = line.find(name);
            assert(position != std::string::npos);
            return std::stoul(line.substr(position + strlen(name)));
        };
        assert(field("index=") == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE);
        assert(field("offset=") == (BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) * BENCH_BUFFER_SIZE);
        uint64_t card = field("card_wait_us=");
        uint64_t metadata = field("metadata_pending_us=");
        uint64_t overlap = field("overlap_us=");
        assert(card >= overlap && metadata >= overlap);
        assert(field("request_us=") >= card + metadata - overlap + field("other_us="));
        assert(field("request_us=") > 0);
        size_t phaseCursor = end + 1;
        uint64_t phaseSum = 0;
        uint32_t dominantTime = 0;
        std::string dominantName = "no_metadata_phase";
        const std::string prefix = "Write phase: ";
        while (Serial.output.compare(phaseCursor, prefix.size(), prefix) == 0) {
            size_t phaseEnd = Serial.output.find('\n', phaseCursor);
            std::string phaseLine = Serial.output.substr(phaseCursor, phaseEnd - phaseCursor);
            size_t separator = phaseLine.find(", observed_us=");
            assert(separator != std::string::npos);
            std::string name = phaseLine.substr(prefix.size(), separator - prefix.size());
            uint32_t duration = std::stoul(phaseLine.substr(separator + strlen(", observed_us=")));
            assert(duration > 0 && name != "unknown");
            phaseSum += duration;
            if (name != "no_metadata_phase" && duration > dominantTime) {
                dominantTime = duration;
                dominantName = name;
            }
            phaseCursor = phaseEnd + 1;
        }
        assert(phaseSum == card + metadata - overlap + field("other_us="));
        std::string expected = "Dominant metadata phase: " + dominantName + ", observed_us=" +
            std::to_string(dominantTime);
        assert(Serial.output.compare(phaseCursor, expected.size(), expected) == 0);
        reports++;
        cursor = end;
    }
    assert(reports == BENCH_WRITE_COUNT);
#else
    assert(Serial.output.find("Write diagnostic:") == std::string::npos);
    assert(Serial.output.find("Write phase:") == std::string::npos);
    assert(Serial.output.find("Max write latency:") == std::string::npos);
    assert(Serial.output.find("Dominant metadata phase:") == std::string::npos);
#endif
}

static void put32(uint8_t *buffer, uint32_t value)
{
    memcpy(buffer, &value, sizeof(value));
}

int main()
{
    mockCard.sectors = 530432;
    mockCard.media.resize(mockCard.sectors * 512);
    const uint32_t clusterCount = 65530;
    const uint32_t fatSectors = ((clusterCount + 2) * 4 + 511) / 512;
    uint8_t *media = mockCard.media.data();
    mbrPartitionEntry_t *partition = reinterpret_cast<mbrPartitionEntry_t *>(media + 446);
    partition->type = MBR_PARTITION_TYPE_FAT32;
    partition->lbaBegin = 1;
    partition->numSectors = 1 + 2 * fatSectors + clusterCount * 8;
    media[510] = 0x55;
    media[511] = 0xAA;
    fatVolumeID_t *volume = reinterpret_cast<fatVolumeID_t *>(media + 512);
    volume->jmpBoot[0] = 0xEB;
    volume->jmpBoot[1] = 0x3C;
    volume->jmpBoot[2] = 0x90;
    volume->fat.bytesPerSector = 512;
    volume->fat.sectorsPerCluster = 8;
    volume->fat.reservedSectorCount = 1;
    volume->fat.numFATs = 2;
    volume->fat.totalSectors32 = partition->numSectors;
    volume->fat.fatDescriptor.fat32.FATSize32 = fatSectors;
    volume->fat.fatDescriptor.fat32.rootCluster = 2;
    media[512 + 510] = 0x55;
    media[512 + 511] = 0xAA;
    for (unsigned index = 0; index < 2; index++) {
        uint8_t *table = media + (2 + index * fatSectors) * 512;
        put32(table, 0x0FFFFFF8);
        put32(table + 4, 0x0FFFFFFF);
        put32(table + 8, 0x0FFFFFFF);
    }
    try {
        benchmarkSetup();
        runBenchmark();
        assert(Serial.output.find("Done.") != std::string::npos);
        checkWriteDiagnostics();
        assert(afatfs_canPowerOff() && !mockCard.selected && !mockCard.commit);
        assert(benchmarkWrittenSectors() == mockCard.programmed);
        assert(mockCard.stopTokens > 0);
        assert(!memcmp(media + 2 * 512, media + (2 + fatSectors) * 512, fatSectors * 512));
        Serial.output.clear();
        runBenchmark();
        assert(Serial.output.find("Done.") != std::string::npos && afatfs_canPowerOff());
        checkWriteDiagnostics();
        assert(!memcmp(media + 2 * 512, media + (2 + fatSectors) * 512, fatSectors * 512));
    } catch (const std::exception &error) {
        std::cerr << Serial.output << '\n' << error.what() << '\n';
        return 1;
    }
    std::cout << "IO," << benchmarkReadSectors() << ',' << benchmarkWrittenSectors() << ',' << mockCard.commands.size() << '\n';
    unsigned readStreams = 0;
    unsigned readStops = 0;
    for (uint32_t packet : mockCard.commands) {
        readStreams += (packet >> 24) == 18;
        readStops += (packet >> 24) == 12;
    }
#if defined(AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT) && !defined(BENCH_BASELINE_CMD17)
    assert(readStreams > 0 && readStreams == readStops);
#endif
    std::cout << "CMD18," << readStreams << ",CMD12," << readStops << '\n';
    std::cout
        << "STM32 SPI integration: real benchmark, filesystem, protocol, repeated writes/reads and mirrored FATs passed.\n";
}
