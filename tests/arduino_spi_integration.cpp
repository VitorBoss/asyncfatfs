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

static void checkWriteSpiDiagnostics()
{
#ifdef AFATFS_DEBUG
    auto field = [](const std::string &line, const char *name) {
        size_t position = line.find(name);
        assert(position != std::string::npos);
        return std::stoull(line.substr(position + strlen(name)));
    };
    auto lineAt = [](size_t position) {
        assert(position != std::string::npos);
        return Serial.output.substr(position, Serial.output.find('\n', position) - position);
    };
    size_t cursor = 0;
    unsigned reports = 0;
    while ((cursor = Serial.output.find("Write SPI commands:", cursor)) != std::string::npos) {
        std::string commands = lineAt(cursor);
        assert(field(commands, "cmd25_attempts=") >= field(commands, "cmd25_accepted="));
        assert(field(commands, "cmd24_attempts=") >= field(commands, "cmd24_accepted="));
        assert(field(commands, "stop_tokens=") == field(commands, "stop_completions="));
        assert(!field(commands, "aborted="));
        std::string blocks = lineAt(Serial.output.find("Write SPI blocks:", cursor));
        assert(field(blocks, "cmd25_sent=") == field(blocks, "cmd25_confirmed="));
        assert(field(blocks, "cmd24_sent=") == field(blocks, "cmd24_confirmed="));
        assert(!field(blocks, "failed="));
        std::string time = lineAt(Serial.output.find("Write SPI time:", cursor));
        assert(field(time, "elapsed_us=") == field(time, "spi_call_us=") + field(time, "crc_cpu_us=") +
            field(time, "wait_non_spi_us=") + field(time, "other_us="));
        assert(field(time, "spi_call_us=") >= field(time, "write_payload_us=") + field(time, "read_payload_us="));
        size_t waitCursor = Serial.output.find("Write card wait:", cursor);
        uint64_t nonSpi = 0;
        for (unsigned index = SDCARD_WRITE_WAIT_RESPONSE; index < SDCARD_WRITE_WAIT_COUNT; index++) {
            std::string wait = lineAt(waitCursor);
            assert(field(wait, "wall_us=") >= field(wait, "spi_us="));
            assert(field(wait, "non_spi_us=") == field(wait, "wall_us=") - field(wait, "spi_us="));
            nonSpi += field(wait, "non_spi_us=");
            waitCursor = Serial.output.find("Write card wait:", waitCursor + 1);
        }
        assert(nonSpi == field(time, "wait_non_spi_us="));
        size_t boundary = Serial.output.find("Write SPI commands:", cursor + 1);
        if (boundary == std::string::npos) {
            boundary = Serial.output.size();
        }
        size_t sessionCursor = cursor;
        uint64_t confirmed = 0;
        unsigned sessionRows = 0;
        while ((sessionCursor = Serial.output.find("Write CMD25 session:", sessionCursor)) < boundary) {
            std::string session = lineAt(sessionCursor);
            assert(session.find("end=stopped_ok") != std::string::npos);
            confirmed += field(session, "confirmed=");
            sessionRows++;
            sessionCursor++;
        }
        std::string totals = lineAt(Serial.output.find("Write CMD25 totals:", cursor));
        assert(sessionRows + field(totals, "dropped_sessions=") == field(totals, "finished="));
        assert(confirmed <= field(blocks, "cmd25_confirmed="));
        if (!field(totals, "dropped_sessions=")) {
            assert(confirmed == field(blocks, "cmd25_confirmed="));
        }
        reports++;
        cursor++;
    }
    assert(reports == BENCH_WRITE_COUNT);
#else
    assert(Serial.output.find("Write SPI commands:") == std::string::npos);
#endif
}

static void checkReadSpiDiagnostics()
{
#ifdef AFATFS_DEBUG
    auto lineAt = [](size_t position) {
        assert(position != std::string::npos);
        return Serial.output.substr(position, Serial.output.find('\n', position) - position);
    };
    auto field = [](const std::string &line, const char *name) {
        size_t position = line.find(name);
        assert(position != std::string::npos);
        return std::stoull(line.substr(position + strlen(name)));
    };
    size_t cursor = Serial.output.find("read speed and latency");
    assert(cursor != std::string::npos);
    unsigned reports = 0;
    while ((cursor = Serial.output.find("Read SPI commands:", cursor)) != std::string::npos) {
        std::string commands = lineAt(cursor);
        assert(field(commands, "cmd18_accepted=") <= field(commands, "cmd18_attempts=") + 1);
        assert(!field(commands, "stop_errors="));
        std::string blocks = lineAt(Serial.output.find("Read SPI blocks:", cursor));
        assert(field(blocks, "cmd18_received=") <= field(blocks, "cmd18_confirmed=") + 1);
        assert(field(blocks, "cmd18_confirmed=") <= field(blocks, "cmd18_received=") + 1);
        assert(field(blocks, "cmd17_received=") == field(blocks, "cmd17_confirmed="));
        assert(!field(blocks, "failed=") && !field(blocks, "crc_errors="));
        std::string time = lineAt(Serial.output.find("Read SPI time:", cursor));
        size_t maximum = Serial.output.rfind("Max read latency:", cursor);
        std::string peak = lineAt(maximum);
        assert(field(peak, "index=") < requestCount);
        assert(field(peak, "offset=") == field(peak, "index=") * BENCH_BUFFER_SIZE);
        size_t previousEnd = Serial.output.rfind('\n', maximum - 1);
        size_t previousStart = Serial.output.rfind('\n', previousEnd - 1) + 1;
        assert(Serial.output[previousStart] >= '0' && Serial.output[previousStart] <= '9');
        assert(field(time, "spi_call_us=") == field(time, "read_payload_us=") + field(time, "control_spi_us="));
        assert(field(time, "read_payload_us=") > 0 && field(time, "spi_bytes=") > transferBytes / 2);
        assert(field(time, "finalize_cpu_us=") >= field(time, "normalize_us=") + field(time, "restore_8bit_us="));
        assert(field(time, "normalize_us=") > 0);
        assert(field(time, "elapsed_us=") == field(time, "spi_call_us=") + field(time, "crc_cpu_us=") +
            field(time, "finalize_cpu_us=") + field(time, "wait_non_spi_us=") + field(time, "other_us="));
        assert(field(time, "spi_irq_count=") > 0);
        size_t waits = Serial.output.find("Read card wait:", cursor);
        uint64_t nonSpi = 0;
        for (unsigned phase = SDCARD_READ_WAIT_TOKEN; phase < SDCARD_READ_WAIT_COUNT; phase++) {
            std::string wait = lineAt(waits);
            assert(field(wait, "wall_us=") >= field(wait, "spi_us="));
            assert(field(wait, "non_spi_us=") == field(wait, "wall_us=") - field(wait, "spi_us="));
            nonSpi += field(wait, "non_spi_us=");
            waits = Serial.output.find("Read card wait:", waits + 1);
        }
        assert(nonSpi == field(time, "wait_non_spi_us="));
        std::string totals = lineAt(Serial.output.find("Read CMD18 totals:", cursor));
        assert(!field(totals, "aborted="));
        size_t boundary = Serial.output.find("Read SPI commands:", cursor + 1);
        if (boundary == std::string::npos) {
            boundary = Serial.output.size();
        }
        size_t sessionCursor = cursor;
        unsigned retained = 0;
        while ((sessionCursor = Serial.output.find("Read CMD18 session:", sessionCursor)) < boundary) {
            std::string session = lineAt(sessionCursor);
            assert(session.find("end=stopped_ok") != std::string::npos || session.find("end=open") != std::string::npos);
            if (session.find("end=stopped_ok") != std::string::npos) {
                retained++;
            }
            sessionCursor++;
        }
        assert(retained + field(totals, "dropped_sessions=") == field(totals, "finished="));
        reports++;
        cursor++;
    }
    assert(reports == BENCH_READ_COUNT);
#else
    assert(Serial.output.find("Read SPI time:") == std::string::npos);
#endif
}

static void put32(uint8_t *buffer, uint32_t value)
{
    memcpy(buffer, &value, sizeof(value));
}

int main()
{
#ifdef AFATFS_DEBUG
    // Give separately timed CPU sections a deterministic nonzero duration.
    benchmarkTimestampStep = 1;
#endif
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
        checkWriteSpiDiagnostics();
        checkReadSpiDiagnostics();
        assert(afatfs_canPowerOff() && !mockCard.selected && !mockCard.commit);
        assert(benchmarkWrittenSectors() == mockCard.programmed);
        assert(mockCard.stopTokens > 0);
        assert(!memcmp(media + 2 * 512, media + (2 + fatSectors) * 512, fatSectors * 512));
        Serial.output.clear();
        runBenchmark();
        assert(Serial.output.find("Done.") != std::string::npos && afatfs_canPowerOff());
        checkWriteDiagnostics();
        checkWriteSpiDiagnostics();
        checkReadSpiDiagnostics();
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
#ifdef AFATFS_DEBUG
    const sdcardWriteTrace_t *trace = benchmarkWriteTraceGet();
    assert(trace->cmd25Accepted && trace->cmd25ConfirmedBlocks > trace->cmd25Accepted * 2);
    std::cout << "CMD25," << trace->cmd25Accepted << ",BLOCKS," << trace->cmd25ConfirmedBlocks
        << ",MIN," << trace->minimumBlocks << ",MAX," << trace->maximumBlocks
        << ",CMD24," << trace->cmd24ConfirmedBlocks << '\n';
#endif
    std::cout
        << "STM32 SPI integration: real benchmark, filesystem, protocol, repeated writes/reads and mirrored FATs passed.\n";
}
