// Adapted from asyncfatfs/examples/sd_benchmark/benchmark.cpp.
// SPI transport reports replaced by SDIO DMA diagnostics; filesystem tracing retained.
// See LICENSE.asyncfatfs for the upstream library license.
#include <Arduino.h>
#include <limits.h>

extern "C" {
#include "asyncfatfs.h"
}
#include "benchmark_port.h"

#ifndef BENCH_BUFFER_SIZE
#define BENCH_BUFFER_SIZE 2048
#endif
#ifndef BENCH_FILE_SIZE_MB
#define BENCH_FILE_SIZE_MB 10
#endif
#ifndef BENCH_WRITE_COUNT
#define BENCH_WRITE_COUNT 2
#endif
#ifndef BENCH_READ_COUNT
#define BENCH_READ_COUNT 2
#endif
#ifndef BENCH_PRE_ALLOCATE
#define BENCH_PRE_ALLOCATE 0
#endif
#ifndef BENCH_SKIP_FIRST_LATENCY
#define BENCH_SKIP_FIRST_LATENCY 1
#endif
// A/B helpers: BENCH_KEEP_FILE leaves BENCH.DAT on the card; BENCH_READ_ONLY skips the write phase and
// reads the BENCH.DAT left by a previous run (so one build can read what another build wrote).
#ifndef BENCH_KEEP_FILE
#define BENCH_KEEP_FILE 0
#endif
#ifndef BENCH_READ_ONLY
#define BENCH_READ_ONLY 0
#endif
#ifndef BENCH_TIMEOUT_MS
#define BENCH_TIMEOUT_MS 30000UL
#endif
#if BENCH_PRE_ALLOCATE && !ASYNCFS_ENABLE_FATFS_API
#error "Preallocation requires ASYNCFS_ENABLE_FATFS_API=1 for the whole library."
#endif

static const uint32_t fileSizeBytes = 1000000UL * BENCH_FILE_SIZE_MB;
static const uint32_t requestCount = fileSizeBytes / BENCH_BUFFER_SIZE;
static const uint32_t transferBytes = requestCount * BENCH_BUFFER_SIZE;
static_assert(BENCH_BUFFER_SIZE > 0, "The buffer must not be empty.");
static_assert(BENCH_FILE_SIZE_MB > 0 && BENCH_FILE_SIZE_MB <= UINT32_MAX / 1000000UL,
    "File size must fit the library's 32-bit API.");
static_assert(requestCount > 0, "File size must contain at least one complete request.");
static_assert(BENCH_WRITE_COUNT > 0 && BENCH_READ_COUNT > 0, "Both phases must run.");

// Application buffer only. The library retains its configured eight-sector cache.
alignas(4) static uint8_t transferBuffer[BENCH_BUFFER_SIZE];
static afatfsFilePtr_t benchmarkFile;
static afatfsFilePtr_t completedFile;
static bool operationComplete;

struct Latencies {
    uint64_t total;
    uint32_t minimum;
    uint32_t maximum;
    uint32_t samples;
};


#if defined(AFATFS_DEBUG) && defined(AFATFS_DEBUG_VERBOSE)
static void printSdioFailure();
#endif

static void haltBenchmark(const __FlashStringHelper *message)
{
    Serial.print(F("ERROR: "));
    Serial.println(message);
    Serial.print(F("filesystem error="));
    Serial.println(static_cast<unsigned>(afatfs_getLastError()));
    benchmarkPrintFailure();
#if defined(AFATFS_DEBUG) && defined(AFATFS_DEBUG_VERBOSE)
    printSdioFailure();
#endif
    // Do not force an unmount or claim that failed/pending writes are durable.
    for (;;) {
        delay(1000);
    }
}

static void pollBenchmark(uint32_t started)
{
    afatfs_poll();
    if (benchmarkBackendFailed() || afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_FATAL) {
        haltBenchmark(F("backend/filesystem failure"));
    }
    if (static_cast<uint32_t>(millis() - started) >= BENCH_TIMEOUT_MS) {
        haltBenchmark(F("operation made no progress before timeout"));
    }
    yield();
}

static void fileCompleted(afatfsFilePtr_t file, void *user)
{
    (void)user;
    completedFile = file;
    operationComplete = true;
}

static void closeCompleted(void *user)
{
    (void)user;
    operationComplete = true;
}

static void waitForFile(uint32_t started)
{
    while (!operationComplete) {
        pollBenchmark(started);
    }
    if (!completedFile || afatfs_ferror(completedFile) != AFATFS_ERROR_NONE) {
        haltBenchmark(F("file operation failed"));
    }
}

static void rewindBenchmark()
{
    operationComplete = false;
    completedFile = nullptr;
    uint32_t started = millis();
    afatfsOperationStatus_e status = afatfs_fseek(benchmarkFile, 0, AFATFS_SEEK_SET, fileCompleted, nullptr);
    if (status == AFATFS_OPERATION_FAILURE) {
        haltBenchmark(F("rewind failed"));
    }
    // IN_PROGRESS already owns the seek; never resubmit it while waiting.
    waitForFile(started);
}

static void syncBenchmark()
{
    operationComplete = false;
    completedFile = nullptr;
    uint32_t started = millis();
    while (!afatfs_fsync(benchmarkFile, fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
}

static void truncateBenchmark()
{
    operationComplete = false;
    completedFile = nullptr;
    uint32_t started = millis();
    while (!afatfs_ftruncate(benchmarkFile, fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
}

#if BENCH_PRE_ALLOCATE
static afatfsRequest_t allocationRequest;
static afatfsError_e allocationResult;

static void allocationCompleted(afatfsError_e result, void *user)
{
    (void)user;
    allocationResult = result;
    operationComplete = true;
}

static void preallocateBenchmark()
{
    operationComplete = false;
    uint32_t started = millis();
    while (!afatfs_expand(&allocationRequest, benchmarkFile, fileSizeBytes, true, allocationCompleted, nullptr)) {
        if (afatfs_getLastError() != AFATFS_ERROR_BUSY) {
            haltBenchmark(F("preallocation rejected"));
        }
        pollBenchmark(started);
    }
    while (!operationComplete) {
        pollBenchmark(started);
    }
    if (allocationResult != AFATFS_ERROR_NONE) {
        haltBenchmark(F("preallocation failed (requires contiguous space)"));
    }
}
#endif

static uint8_t patternByte(uint32_t position)
{
    if (position == BENCH_BUFFER_SIZE - 1) {
        return '\n';
    }
    if (BENCH_BUFFER_SIZE > 1 && position == BENCH_BUFFER_SIZE - 2) {
        return '\r';
    }
    return static_cast<uint8_t>('A' + position % 26);
}



#include "benchmark_trace.inc"

#ifdef AFATFS_DEBUG
static void transferRequest(bool writing, WriteDiagnostic *diagnostic = nullptr)
#else
static void transferRequest(bool writing)
#endif
{
    uint32_t accepted = 0;
    uint32_t progressed = millis();
#ifdef AFATFS_DEBUG
    uint8_t flags = diagnostic ? diagnosticFlags() : 0;
    uint32_t timestamp = diagnostic ? micros() : 0;
#endif
    while (accepted < BENCH_BUFFER_SIZE) {
        uint32_t count;
#ifdef AFATFS_DEBUG
        uint32_t callStarted = diagnostic ? micros() : 0;
#endif
        if (writing) {
            count = afatfs_fwrite(benchmarkFile, transferBuffer + accepted, BENCH_BUFFER_SIZE - accepted);
        } else {
            count = afatfs_fread(benchmarkFile, transferBuffer + accepted, BENCH_BUFFER_SIZE - accepted);
        }
#ifdef AFATFS_DEBUG
        if (diagnostic) {
            uint32_t callUs = micros() - callStarted;
            diagnostic->writeCalls++;
            if (callUs > diagnostic->maximumWriteUs) {
                diagnostic->maximumWriteUs = callUs;
            }
            sampleDiagnostic(diagnostic, &timestamp, &flags);
        }
#endif
        if (count) {
            accepted += count;
            progressed = millis();
        }
        afatfsError_e error = afatfs_ferror(benchmarkFile);
        if (error != AFATFS_ERROR_NONE && error != AFATFS_ERROR_BUSY) {
            haltBenchmark(F("read/write failed"));
        }
        if (!writing && !count && afatfs_feof(benchmarkFile)) {
            haltBenchmark(F("unexpected end of file"));
        }
        if (accepted < BENCH_BUFFER_SIZE) {
#ifdef AFATFS_DEBUG
            callStarted = diagnostic ? micros() : 0;
#endif
            pollBenchmark(progressed);
#ifdef AFATFS_DEBUG
            if (diagnostic) {
                uint32_t callUs = micros() - callStarted;
                diagnostic->pollCalls++;
                if (callUs > diagnostic->maximumPollUs) {
                    diagnostic->maximumPollUs = callUs;
                }
                sampleDiagnostic(diagnostic, &timestamp, &flags);
            }
#endif
        }
    }
#ifdef AFATFS_DEBUG
    if (diagnostic) {
        sampleDiagnostic(diagnostic, &timestamp, &flags);
    }
#endif
}

static void recordLatency(Latencies *latencies, uint32_t elapsed)
{
    latencies->total += elapsed;
    latencies->samples++;
    if (elapsed < latencies->minimum) {
        latencies->minimum = elapsed;
    }
    if (elapsed > latencies->maximum) {
        latencies->maximum = elapsed;
    }
}

static void printResult(uint32_t elapsed, const Latencies *latencies)
{
    // bytes / milliseconds equals decimal KB/s. Avoid a zero denominator.
    Serial.print(static_cast<float>(transferBytes) / (elapsed ? elapsed : 1), 2);
    Serial.print(',');
    Serial.print(latencies->maximum);
    Serial.print(',');
    Serial.print(latencies->samples ? latencies->minimum : 0);
    Serial.print(',');
    Serial.println(latencies->samples ? static_cast<uint32_t>(latencies->total / latencies->samples) : 0);
}

static void runPass(bool writing)
{
    rewindBenchmark();
    if (writing) {
        truncateBenchmark();
#if BENCH_PRE_ALLOCATE
        preallocateBenchmark();
#endif
    }
    Latencies latencies = {0, UINT32_MAX, 0, 0};
#ifdef AFATFS_DEBUG
    WriteDiagnostic diagnostic = {};
    WriteDiagnostic currentDiagnostic = {};
    WriteDiagnostic peakDiagnostic = {};
    uint32_t finalSyncUs = 0;
    uint32_t maximumRequestIndex = UINT32_MAX;
    if (writing) {
        afatfs_findTraceBegin();
        benchmarkWriteTraceBegin();
    } else {
        benchmarkReadTraceBegin();
    }
#endif
    bool skipping = BENCH_SKIP_FIRST_LATENCY;
    // Data verification is excluded from the speed so KB/s measures the library.
    uint32_t verifyUs = 0;
    uint32_t started = millis();
    for (uint32_t request = 0; request < requestCount; request++) {
        if (!writing) {
            transferBuffer[BENCH_BUFFER_SIZE - 1] = 0;
        }
#ifdef AFATFS_DEBUG
        if (writing) {
            currentDiagnostic = {};
            sdcard_sdioTraceRequestBegin(request, request * BENCH_BUFFER_SIZE);
        }
#endif
        uint32_t timestamp = micros();
#ifdef AFATFS_DEBUG
        if (writing && request == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) {
            afatfs_findTraceCapture(true);
        }
        transferRequest(writing,
            writing ? &currentDiagnostic : nullptr);
        if (writing && request == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) {
            afatfs_findTraceCapture(false);
        }
#else
        transferRequest(writing);
#endif
        uint32_t elapsed = static_cast<uint32_t>(micros() - timestamp);
#ifdef AFATFS_DEBUG
        if (writing && request == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) {
            diagnostic = currentDiagnostic;
            diagnostic.requestTime = elapsed;
        }
#endif
#ifdef AFATFS_DEBUG
        bool retainPeak = !skipping && (!latencies.samples || elapsed > latencies.maximum);
        if (writing) {
            currentDiagnostic.requestTime = elapsed;
            if (retainPeak) {
                peakDiagnostic = currentDiagnostic;
            }
            sdcard_sdioTraceRequestEnd(elapsed, retainPeak);
        }
#endif
        if (skipping) {
            // Match the original cache-warmup threshold, without treating it as an ACK.
            skipping = writing && (request + 1) * BENCH_BUFFER_SIZE < FAT_SUPPORTED_SECTOR_SIZE;
        } else {
#ifdef AFATFS_DEBUG
            if (!latencies.samples || elapsed > latencies.maximum) {
                maximumRequestIndex = request;
            }
#endif
            recordLatency(&latencies, elapsed);
        }
        if (!writing) {
            uint32_t verifyStarted = micros();
            for (uint32_t index = 0; index < BENCH_BUFFER_SIZE; index++) {
                if (transferBuffer[index] != patternByte(index)) {
                    haltBenchmark(F("data check failed"));
                }
            }
            verifyUs += static_cast<uint32_t>(micros() - verifyStarted);
        }
    }
    if (writing) {
#if BENCH_PRE_ALLOCATE
        // expand(true) publishes the reserved length. Remove the unused tail
        // when the original whole-request rounding did not fill that length.
        truncateBenchmark();
#endif
#ifdef AFATFS_DEBUG
        uint32_t syncStarted = micros();
#endif
        syncBenchmark();
#ifdef AFATFS_DEBUG
        finalSyncUs = micros() - syncStarted;
#endif
    }
    uint32_t elapsed = static_cast<uint32_t>(millis() - started) - verifyUs / 1000U;
    uint32_t size = 0;
    // A read at a cluster boundary can leave asynchronous cursor work pending.
    while (!afatfs_fGetSize(benchmarkFile, &size)) {
        pollBenchmark(started);
    }
    if (size != transferBytes) {
        haltBenchmark(F("file size mismatch"));
    }
#ifdef AFATFS_DEBUG
    if (writing) {
        benchmarkWriteTraceEnd();
    } else {
        benchmarkReadTraceEnd();
    }
#endif
    printResult(elapsed, &latencies);
#ifdef AFATFS_DEBUG
    if (writing) {
        if (maximumRequestIndex == UINT32_MAX) {
            Serial.println(F("Max write latency: no measured samples"));
        } else {
            // Every request completes its full buffer. Derive the starting file
            // position without another stored counter or a filesystem query.
            Serial.print(F("Max write latency: index="));
            Serial.print(maximumRequestIndex);
            Serial.print(F(", offset="));
            Serial.print(maximumRequestIndex * BENCH_BUFFER_SIZE);
            Serial.println(F(" bytes (index and offset are zero-based)"));
        }
        if (maximumRequestIndex != UINT32_MAX) {
            Serial.print(F("Peak write diagnostic: index="));
            Serial.print(maximumRequestIndex);
            Serial.print(F(", offset="));
            Serial.print(maximumRequestIndex * BENCH_BUFFER_SIZE);
            Serial.print(F(", request_us="));
            Serial.print(peakDiagnostic.requestTime);
            Serial.print(F(", fwrite_calls="));
            Serial.print(peakDiagnostic.writeCalls);
            Serial.print(F(", longest_fwrite_us="));
            Serial.print(peakDiagnostic.maximumWriteUs);
            Serial.print(F(", poll_calls="));
            Serial.print(peakDiagnostic.pollCalls);
            Serial.print(F(", longest_poll_with_yield_us="));
            Serial.println(peakDiagnostic.maximumPollUs);
            printWritePhases(&peakDiagnostic);
        }
        Serial.print(F("Final fsync: elapsed_us="));
        Serial.println(finalSyncUs);
        if (BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE < requestCount) {
            Serial.print(F("Write diagnostic: index="));
            Serial.print(BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE);
            Serial.print(F(", offset="));
            Serial.print((BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) * BENCH_BUFFER_SIZE);
            Serial.print(F(", request_us="));
            Serial.print(diagnostic.requestTime);
            Serial.print(F(", card_wait_us="));
            Serial.print(diagnostic.intervals[diagnosticCardWaiting] + diagnostic.intervals[diagnosticOverlap]);
            Serial.print(F(", metadata_pending_us="));
            Serial.print(diagnostic.intervals[diagnosticMetadataPending] + diagnostic.intervals[diagnosticOverlap]);
            Serial.print(F(", overlap_us="));
            Serial.print(diagnostic.intervals[diagnosticOverlap]);
            Serial.print(F(", other_us="));
            Serial.println(diagnostic.intervals[diagnosticOther]);
            printWritePhases(&diagnostic);
        } else {
            Serial.println(F("Write diagnostic: 3 MiB is outside this pass"));
        }
        printFindTrace();
        printSdioTrace();
    } else {
        printReadMaximum(maximumRequestIndex);
        printSdioTrace();
    }
#endif
}

// Where the file landed: read speed can depend on its position on the card.
static void printFileLayout()
{
    const exFatFileEntry_t *exEntry;
    const exFatStreamEntry_t *stream;
    if (afatfs_fGetExFatFileInfo(benchmarkFile, &exEntry, &stream) && stream) {
        Serial.print(F("File layout: exFAT, firstCluster="));
        Serial.print(stream->firstCluster);
        Serial.print(F(", dataLength="));
        Serial.print(static_cast<uint32_t>(stream->dataSize));
        Serial.print(F(", contiguous="));
        Serial.println((stream->flags & 2) ? 1 : 0);
        return;
    }
    fatDirectoryEntry_t *entry = nullptr;
    uint32_t started = millis();
    while (!afatfs_fGetFileInfo(benchmarkFile, &entry)) {
        pollBenchmark(started);
    }
    Serial.print(F("File layout: FAT, firstCluster="));
    Serial.print((static_cast<uint32_t>(entry->firstClusterHigh) << 16) | entry->firstClusterLow);
    Serial.print(F(", size="));
    Serial.println(entry->fileSize);
}

static void runBenchmark()
{
    if (!benchmarkBeginCard()) {
        haltBenchmark(F("card initialization failed"));
    }
    uint32_t started = millis();
    while (!benchmarkCardReady()) {
        sdcard_poll();
        if (benchmarkBackendFailed()) {
            haltBenchmark(F("card initialization failed"));
        }
        if (static_cast<uint32_t>(millis() - started) >= BENCH_TIMEOUT_MS) {
            haltBenchmark(F("card initialization timed out"));
        }
        yield();
    }
    afatfs_init();
    started = millis();
    while (afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY) {
        pollBenchmark(started);
    }
    if (afatfs_isReadOnly()) {
        haltBenchmark(F("volume is read-only"));
    }
    Serial.print(F("Card size GB (1E9 bytes): "));
    Serial.println(static_cast<double>(benchmarkSectorCount()) * FAT_SUPPORTED_SECTOR_SIZE / 1E9, 3);
    Serial.print(F("FILE_SIZE_MB="));
    Serial.println(BENCH_FILE_SIZE_MB);
    Serial.print(F("BUF_SIZE="));
    Serial.println(BENCH_BUFFER_SIZE);
    Serial.print(F("Actual bytes/pass="));
    Serial.println(transferBytes);
    Serial.print(F("PRE_ALLOCATE="));
    Serial.println(BENCH_PRE_ALLOCATE);
#ifdef AFATFS_DEBUG
    Serial.print(F("SDIO tracing=ON, record capacity="));
    Serial.println(ASYNCFATFS_SDIO_TRACE_CAPACITY);
#ifdef AFATFS_ENABLE_JOURNAL
    Serial.println(F("JOURNAL=ON (exFAT/FAT32)"));
#else
    Serial.println(F("JOURNAL=OFF (exFAT/FAT32)"));
#endif
#endif

#if !BENCH_READ_ONLY
    operationComplete = false;
    completedFile = nullptr;
    started = millis();
    while (!afatfs_fopen("BENCH.DAT", "w+", fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
    benchmarkFile = completedFile;
    for (uint32_t index = 0; index < BENCH_BUFFER_SIZE; index++) {
        transferBuffer[index] = patternByte(index);
    }
    Serial.println(F("\nwrite speed and latency\n"));
    Serial.println(F("speed,max,min,avg\nKB/Sec,usec,usec,usec"));
    for (unsigned pass = 0; pass < BENCH_WRITE_COUNT; pass++) {
        runPass(true);
    }
    // Close and reopen to measure the read-only filesystem path.
    operationComplete = false;
    started = millis();
    while (!afatfs_fclose(benchmarkFile, closeCompleted, nullptr)) {
        pollBenchmark(started);
    }
    while (!operationComplete) {
        pollBenchmark(started);
    }
    benchmarkFile = nullptr;
#endif
    operationComplete = false;
    completedFile = nullptr;
    started = millis();
    while (!afatfs_fopen("BENCH.DAT", "r", fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
    benchmarkFile = completedFile;
    printFileLayout();
    Serial.println(F("\nread speed and latency\n"));
    Serial.println(F("speed,max,min,avg\nKB/Sec,usec,usec,usec"));
    for (unsigned pass = 0; pass < BENCH_READ_COUNT; pass++) {
        runPass(false);
    }
    operationComplete = false;
    started = millis();
    while (!afatfs_fclose(benchmarkFile, closeCompleted, nullptr)) {
        pollBenchmark(started);
    }
    while (!operationComplete) {
        pollBenchmark(started);
    }
    benchmarkFile = nullptr;
#if !BENCH_KEEP_FILE && !BENCH_READ_ONLY
    // Remove BENCH.DAT. Unlink truncates first, so it needs a writable handle:
    // reopen with "r+" (the "r" handle above is closed and cannot be unlinked).
    operationComplete = false;
    completedFile = nullptr;
    while (!afatfs_fopen("BENCH.DAT", "r+", fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
    benchmarkFile = completedFile;
    operationComplete = false;
    while (!afatfs_funlink(benchmarkFile, closeCompleted, nullptr)) {
        pollBenchmark(started);
    }
    while (!operationComplete) {
        pollBenchmark(started);
    }
    benchmarkFile = nullptr;
#endif
    started = millis();
    while (!afatfs_destroy(false)) {
        pollBenchmark(started);
    }
    if (!afatfs_canPowerOff()) {
        haltBenchmark(F("shutdown did not reach a durable state"));
    }
    benchmarkEndCard();
    Serial.print(F("\nBackend sectors read/written (including metadata): "));
    Serial.print(benchmarkReadSectors());
    Serial.print('/');
    Serial.println(benchmarkWrittenSectors());
    Serial.println(F("Done. Send a character to repeat."));
}

void benchmarkSetup()
{
    Serial.begin(115200);
    while (!Serial) {
        yield();
    }
    delay(1000);
    Serial.println(F("AsyncFatFS benchmark: replaces BENCH.DAT on the mounted card."));
    Serial.println(F("Write latency = buffer acceptance; write speed includes final fsync."));
}

void benchmarkLoop()
{
    static bool ran = false;
    if (ran && !Serial.available()) {
        yield();
        return;
    }
    while (Serial.available()) {
        Serial.read();
    }
    ran = true;
    runBenchmark();
}
