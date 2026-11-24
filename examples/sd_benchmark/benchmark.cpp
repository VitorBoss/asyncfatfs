// Adapted from _sdBenchmark/src/bench.ino: AsyncFatFS owns the filesystem.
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
#define BENCH_FILE_SIZE_MB 5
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

static void haltBenchmark(const __FlashStringHelper *message)
{
    Serial.print(F("ERROR: "));
    Serial.println(message);
    Serial.print(F("filesystem error="));
    Serial.println(static_cast<unsigned>(afatfs_getLastError()));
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

#ifdef AFATFS_DEBUG
// One diagnostic request per write pass. All counters live on the caller's stack.
enum DiagnosticPhase {
    diagnosticOther = 0,
    diagnosticCardWaiting = 1,
    diagnosticMetadataPending = 2,
    diagnosticOverlap = diagnosticCardWaiting | diagnosticMetadataPending,
    diagnosticPhaseCount = 4,
    diagnosticPhaseShift = 2
};

struct WriteDiagnostic {
    uint32_t intervals[diagnosticPhaseCount];
    uint32_t requestTime;
    uint32_t phaseTime[AFATFS_WRITE_PHASE_COUNT];
};

static_assert(AFATFS_WRITE_PHASE_COUNT <= 64, "Diagnostic phase and two flags must fit one byte.");

#define BENCH_DIAGNOSTIC_OFFSET (3UL * 1024UL * 1024UL)

static uint8_t diagnosticFlags()
{
    return static_cast<uint8_t>((benchmarkWaitingForCard() ? diagnosticCardWaiting : diagnosticOther) |
        (afatfs_metadataOperationPending(benchmarkFile) ? diagnosticMetadataPending : diagnosticOther) |
        (afatfs_writeDiagnosticPhase(benchmarkFile) << diagnosticPhaseShift));
}

static void sampleDiagnostic(WriteDiagnostic *diagnostic, uint32_t *timestamp, uint8_t *flags)
{
    uint32_t now = micros();
    uint32_t elapsed = static_cast<uint32_t>(now - *timestamp);
    diagnostic->intervals[*flags & diagnosticOverlap] += elapsed;
    diagnostic->phaseTime[*flags >> diagnosticPhaseShift] += elapsed;
    *timestamp = now;
    *flags = diagnosticFlags();
}

static const __FlashStringHelper *writePhaseName(uint8_t phase)
{
    switch (phase) {
        case AFATFS_WRITE_PHASE_NONE:
            return F("no_metadata_phase");
        case AFATFS_WRITE_PHASE_FILE_OPERATION:
            return F("file.operation");
        case AFATFS_WRITE_PHASE_FAT_CURSOR:
            return F("file.fat_cursor");
        case AFATFS_WRITE_PHASE_ALLOC_FIND:
            return F("allocation.find_free");
        case AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN:
            return F("allocation.find_free.bitmap_scan");
        case AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE:
            return F("allocation.find_free.cache_pressure");
        case AFATFS_WRITE_PHASE_FIND_CACHE_FLUSH:
            return F("allocation.find_free.cache_flush");
        case AFATFS_WRITE_PHASE_FIND_BITMAP_READ:
            return F("allocation.find_free.bitmap_read");
        case AFATFS_WRITE_PHASE_FIND_BITMAP_CHAIN:
            return F("allocation.find_free.bitmap_chain");
        case AFATFS_WRITE_PHASE_ALLOC_BITMAP:
            return F("allocation.bitmap");
        case AFATFS_WRITE_PHASE_ALLOC_CONVERT_CHAIN:
            return F("allocation.convert_chain");
        case AFATFS_WRITE_PHASE_ALLOC_ZERO_DIRECTORY:
            return F("allocation.zero_directory");
        case AFATFS_WRITE_PHASE_ALLOC_FAT_DURABLE:
            return F("allocation.wait_fat_durable");
        case AFATFS_WRITE_PHASE_ALLOC_BITMAP_DURABLE:
            return F("allocation.wait_bitmap_durable");
        case AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT1:
            return F("allocation.update_fat1");
        case AFATFS_WRITE_PHASE_ALLOC_NEW_CLUSTER_DURABLE:
            return F("allocation.wait_new_cluster_durable");
        case AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT2:
            return F("allocation.update_fat2");
        case AFATFS_WRITE_PHASE_ALLOC_UPDATE_DIRECTORY:
            return F("allocation.update_directory");
        case AFATFS_WRITE_PHASE_ALLOC_COMPLETE:
            return F("allocation.complete");
        case AFATFS_WRITE_PHASE_ALLOC_FAILURE:
            return F("allocation.failure");
        case AFATFS_WRITE_PHASE_ALLOC_BATCH_FIND:
            return F("allocation.batch_find");
        case AFATFS_WRITE_PHASE_ALLOC_BATCH_LINKS:
            return F("allocation.batch_links");
        case AFATFS_WRITE_PHASE_ALLOC_BATCH_DURABLE:
            return F("allocation.batch_wait_durable");
        case AFATFS_WRITE_PHASE_ALLOC_COLLECT:
            return F("allocation.collect");
        case AFATFS_WRITE_PHASE_SUPERCLUSTER_SETUP:
            return F("supercluster.setup");
        case AFATFS_WRITE_PHASE_SUPERCLUSTER_FAT:
            return F("supercluster.update_fat");
        case AFATFS_WRITE_PHASE_SUPERCLUSTER_DIRECTORY:
            return F("supercluster.update_directory");
        case AFATFS_WRITE_PHASE_JOURNAL_START:
            return F("journal.start");
        case AFATFS_WRITE_PHASE_JOURNAL_INDEX_READ:
            return F("journal.index_read");
        case AFATFS_WRITE_PHASE_JOURNAL_IMAGE_WRITE:
            return F("journal.image_write");
        case AFATFS_WRITE_PHASE_JOURNAL_RECORD_WRITE:
            return F("journal.record_write");
        case AFATFS_WRITE_PHASE_JOURNAL_RECORD_HEADER:
            return F("journal.record_header");
        case AFATFS_WRITE_PHASE_JOURNAL_CAPTURE_DONE:
            return F("journal.capture_done");
        case AFATFS_WRITE_PHASE_JOURNAL_COMMIT:
            return F("journal.commit");
        case AFATFS_WRITE_PHASE_JOURNAL_ERROR:
            return F("journal.error");
        default:
            return F("unknown");
    }
}

static void printWritePhases(const WriteDiagnostic *diagnostic)
{
    uint32_t findTotal = diagnostic->phaseTime[AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN] +
        diagnostic->phaseTime[AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE] +
        diagnostic->phaseTime[AFATFS_WRITE_PHASE_FIND_CACHE_FLUSH] +
        diagnostic->phaseTime[AFATFS_WRITE_PHASE_FIND_BITMAP_READ] +
        diagnostic->phaseTime[AFATFS_WRITE_PHASE_FIND_BITMAP_CHAIN];
    if (findTotal) {
        Serial.print(F("Find-free detail total: observed_us="));
        Serial.println(findTotal);
    }
    uint8_t dominant = AFATFS_WRITE_PHASE_NONE;
    for (uint8_t phase = 0; phase < AFATFS_WRITE_PHASE_COUNT; phase++) {
        if (!diagnostic->phaseTime[phase]) {
            continue;
        }
        Serial.print(F("Write phase: "));
        Serial.print(writePhaseName(phase));
        Serial.print(F(", observed_us="));
        Serial.println(diagnostic->phaseTime[phase]);
        if (phase != AFATFS_WRITE_PHASE_NONE &&
            (dominant == AFATFS_WRITE_PHASE_NONE || diagnostic->phaseTime[phase] > diagnostic->phaseTime[dominant])) {
            dominant = phase;
        }
    }
    Serial.print(F("Dominant metadata phase: "));
    Serial.print(writePhaseName(dominant));
    Serial.print(F(", observed_us="));
    Serial.println(dominant == AFATFS_WRITE_PHASE_NONE ? 0 : diagnostic->phaseTime[dominant]);
}

#endif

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
        if (writing) {
            count = afatfs_fwrite(benchmarkFile, transferBuffer + accepted, BENCH_BUFFER_SIZE - accepted);
        } else {
            count = afatfs_fread(benchmarkFile, transferBuffer + accepted, BENCH_BUFFER_SIZE - accepted);
        }
#ifdef AFATFS_DEBUG
        if (diagnostic) {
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
            pollBenchmark(progressed);
#ifdef AFATFS_DEBUG
            if (diagnostic) {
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
    uint32_t maximumWriteIndex = UINT32_MAX;
#endif
    bool skipping = BENCH_SKIP_FIRST_LATENCY;
    uint32_t started = millis();
    for (uint32_t request = 0; request < requestCount; request++) {
        if (!writing) {
            transferBuffer[BENCH_BUFFER_SIZE - 1] = 0;
        }
        uint32_t timestamp = micros();
#ifdef AFATFS_DEBUG
        transferRequest(writing,
            writing && request == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE ? &diagnostic : nullptr);
#else
        transferRequest(writing);
#endif
        uint32_t elapsed = static_cast<uint32_t>(micros() - timestamp);
#ifdef AFATFS_DEBUG
        if (writing && request == BENCH_DIAGNOSTIC_OFFSET / BENCH_BUFFER_SIZE) {
            diagnostic.requestTime = elapsed;
        }
#endif
        if (skipping) {
            // Match the original cache-warmup threshold, without treating it as an ACK.
            skipping = writing && (request + 1) * BENCH_BUFFER_SIZE < FAT_SUPPORTED_SECTOR_SIZE;
        } else {
#ifdef AFATFS_DEBUG
            if (writing && (!latencies.samples || elapsed > latencies.maximum)) {
                maximumWriteIndex = request;
            }
#endif
            recordLatency(&latencies, elapsed);
        }
        if (!writing) {
            for (uint32_t index = 0; index < BENCH_BUFFER_SIZE; index++) {
                if (transferBuffer[index] != patternByte(index)) {
                    haltBenchmark(F("data check failed"));
                }
            }
        }
    }
    if (writing) {
#if BENCH_PRE_ALLOCATE
        // expand(true) publishes the reserved length. Remove the unused tail
        // when the original whole-request rounding did not fill that length.
        truncateBenchmark();
#endif
        syncBenchmark();
    }
    uint32_t elapsed = static_cast<uint32_t>(millis() - started);
    uint32_t size = 0;
    // A read at a cluster boundary can leave asynchronous cursor work pending.
    while (!afatfs_fGetSize(benchmarkFile, &size)) {
        pollBenchmark(started);
    }
    if (size != transferBytes) {
        haltBenchmark(F("file size mismatch"));
    }
    printResult(elapsed, &latencies);
#ifdef AFATFS_DEBUG
    if (writing) {
        if (maximumWriteIndex == UINT32_MAX) {
            Serial.println(F("Max write latency: no measured samples"));
        } else {
            // Every request completes its full buffer. Derive the starting file
            // position without another stored counter or a filesystem query.
            Serial.print(F("Max write latency: index="));
            Serial.print(maximumWriteIndex);
            Serial.print(F(", offset="));
            Serial.print(maximumWriteIndex * BENCH_BUFFER_SIZE);
            Serial.println(F(" bytes (index and offset are zero-based)"));
        }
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
    }
#endif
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
#ifdef AFATFS_ENABLE_JOURNAL
    Serial.println(F("JOURNAL=ON (exFAT/FAT32)"));
#else
    Serial.println(F("JOURNAL=OFF (exFAT/FAT32; no journal recovery)"));
#endif
#endif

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
    // Release the writer before requesting bounded, read-only CMD18 sessions.
    operationComplete = false;
    started = millis();
    while (!afatfs_fclose(benchmarkFile, closeCompleted, nullptr)) {
        pollBenchmark(started);
    }
    while (!operationComplete) {
        pollBenchmark(started);
    }
    benchmarkFile = nullptr;
    operationComplete = false;
    completedFile = nullptr;
    while (!afatfs_fopen("BENCH.DAT", "r", fileCompleted, nullptr)) {
        pollBenchmark(started);
    }
    waitForFile(started);
    benchmarkFile = completedFile;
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
    Serial.println(F("Type any character to start"));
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
