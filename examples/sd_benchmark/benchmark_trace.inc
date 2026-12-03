// Benchmark trace sampling and printing; included with the existing private context.
// This is an implementation fragment, not a standalone translation unit.
#ifdef AFATFS_DEBUG
static void printBackendFailure()
{
    const sdcardSpiFailure_t *failure = sdcardSpi_getFailure();
    if (!failure->recorded) {
        return;
    }
    Serial.print(F("SPI failure: state="));
    Serial.print(failure->protocolState);
    Serial.print(F(", command_phase="));
    Serial.print(failure->commandPhase);
    Serial.print(F(", phase="));
    Serial.print(failure->phase);
    Serial.print(F(", last_byte="));
    Serial.print(failure->lastByte);
    Serial.print(F(", transfer_state="));
    Serial.print(failure->transferState);
    Serial.print(F(", hal_start="));
    Serial.print(failure->startResult);
    Serial.print(F(", hal_state="));
    Serial.print(failure->halState);
    Serial.print(F(", hal_error="));
    Serial.print(failure->halError);
    Serial.print(F(", sr="));
    Serial.print(failure->statusRegister);
    Serial.print(F(", cr2="));
    Serial.print(failure->controlRegister);
    Serial.print(F(", tx_remaining="));
    Serial.print(failure->transmitRemaining);
    Serial.print(F(", rx_remaining="));
    Serial.print(failure->receiveRemaining);
    Serial.print(F(", irq_count="));
    Serial.println(failure->interrupts);
}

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

static void printFindEviction(const afatfsFindTraceEviction_t *detail)
{
    const afatfsFindTraceCache_t *victim = &detail->cache[detail->victimIndex];
    Serial.print(F("Bitmap eviction detail: victim_slot="));
    Serial.print(detail->victimIndex);
    Serial.print(F(", victim_sector="));
    Serial.print(victim->sector);
    Serial.print(F(", replaced_by="));
    Serial.print(detail->replacement);
    Serial.print(F(", request_flags="));
    Serial.print(detail->requestFlags);
    Serial.print(F(", dirty_entries="));
    Serial.print(detail->dirtyEntries);
    Serial.print(F(", released_dirty="));
    Serial.print(detail->releasedDirty);
    Serial.print(F(", flush_in_progress="));
    Serial.println(detail->flushInProgress);
    Serial.print(F("Bitmap eviction preference: "));
    if (victim->discardable) {
        Serial.println(F("victim_discardable_bypasses_metadata_preference"));
    } else if (!detail->releasedDirty) {
        Serial.println(F("no_unlocked_dirty_discardable_data"));
    } else {
        Serial.println(F("unexpected_preference_bypass"));
    }
    if (detail->writerMatched) {
        Serial.print(F("Bitmap replacement file cursor: offset="));
        Serial.print(detail->writerOffset);
        Serial.print(F(", cluster="));
        Serial.print(detail->writerCluster);
        Serial.print(F(", read_enabled="));
        Serial.print(detail->writerRead);
        Serial.print(F(", write_enabled="));
        Serial.println(detail->writerWrite);
    }
    Serial.println(F("Cache states: 0=empty 1=sync 2=reading 3=writing 4=dirty; flags: R1 W2 LOCK4 DISCARD8 RETAIN16 META32 PAYLOAD64"));
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsFindTraceCache_t *entry = &detail->cache[index];
        Serial.print(F("Eviction cache slot="));
        Serial.print(index);
        Serial.print(F(", sector="));
        Serial.print(entry->sector);
        Serial.print(F(", state="));
        Serial.print(entry->state);
        Serial.print(F(", locked="));
        Serial.print(entry->locked);
        Serial.print(F(", retain="));
        Serial.print(entry->retainCount);
        Serial.print(F(", discardable="));
        Serial.print(entry->discardable);
        Serial.print(F(", bitmap="));
        Serial.print(entry->bitmap);
        Serial.print(F(", access_age="));
        Serial.print(detail->cacheTimer - entry->accessTimestamp);
        Serial.print(F(", write_timestamp="));
        Serial.println(entry->writeTimestamp);
    }
}

static const __FlashStringHelper *writeStopReason(uint8_t reason)
{
    switch (reason) {
        case SDCARD_WRITE_STOP_HINT_END:
            return F("hint_exhausted");
        case SDCARD_WRITE_STOP_EXPLICIT:
            return F("explicit_flush");
        case SDCARD_WRITE_STOP_READ_SWITCH:
            return F("read_switch");
        case SDCARD_WRITE_STOP_NONCONTIGUOUS:
            return F("noncontiguous_write");
        case SDCARD_WRITE_STOP_RESET:
            return F("reset");
        default:
            return F("none");
    }
}

static void printWriteSession(const sdcardWriteSessionTrace_t *session, uint32_t index)
{
    Serial.print(F("Write CMD25 session: index="));
    Serial.print(index);
    Serial.print(F(", first_lba="));
    Serial.print(session->firstBlock);
    Serial.print(F(", hint_blocks="));
    Serial.print(session->plannedBlocks);
    Serial.print(F(", sent="));
    Serial.print(session->sentBlocks);
    Serial.print(F(", confirmed="));
    Serial.print(session->confirmedBlocks);
    Serial.print(F(", stop_reason="));
    Serial.print(writeStopReason(session->stopReason));
    Serial.print(F(", end="));
    switch (session->end) {
        case SDCARD_WRITE_SESSION_STOPPED:
            Serial.print(F("stopped_ok"));
            break;
        case SDCARD_WRITE_SESSION_STATUS_ERROR:
            Serial.print(F("status_error"));
            break;
        case SDCARD_WRITE_SESSION_ABORTED:
            Serial.print(F("aborted"));
            break;
        default:
            Serial.print(F("open"));
            break;
    }
    Serial.print(F(", carried="));
    Serial.print(session->carried);
    Serial.print(F(", abort_state="));
    Serial.print(session->abortState);
    Serial.print(F(", spi_call_us="));
    Serial.print(session->spiUs);
    Serial.print(F(", wait_wall_us="));
    Serial.print(session->waitWallUs);
    Serial.print(F(", wait_spi_us="));
    Serial.println(session->waitSpiUs);
}

static const __FlashStringHelper *readStopName(uint8_t value)
{
    switch (value) {
        case SDCARD_READ_STOP_NONE:
            return F("none");
        case SDCARD_READ_STOP_HINT_END:
            return F("hint_exhausted");
        case SDCARD_READ_STOP_EXPLICIT:
            return F("explicit");
        case SDCARD_READ_STOP_WRITE_SWITCH:
            return F("write_switch");
        case SDCARD_READ_STOP_NONCONTIGUOUS:
            return F("noncontiguous");
        case SDCARD_READ_STOP_CRC_ERROR:
            return F("crc_error");
        case SDCARD_READ_STOP_IO_ERROR:
            return F("io_error");
        case SDCARD_READ_STOP_RESET:
            return F("reset");
        default:
            return F("unknown");
    }
}

static const __FlashStringHelper *readEndName(uint8_t value)
{
    switch (value) {
        case SDCARD_READ_SESSION_OPEN:
            return F("open");
        case SDCARD_READ_SESSION_STOPPED:
            return F("stopped_ok");
        case SDCARD_READ_SESSION_CRC_ERROR:
            return F("crc_error");
        case SDCARD_READ_SESSION_STOP_ERROR:
            return F("stop_error");
        case SDCARD_READ_SESSION_ABORTED:
            return F("aborted");
        default:
            return F("unknown");
    }
}

static void printReadSession(const sdcardReadSessionTrace_t *session, uint32_t index)
{
    Serial.print(F("Read CMD18 session: index="));
    Serial.print(index);
    Serial.print(F(", first_lba="));
    Serial.print(session->firstBlock);
    Serial.print(F(", hint_blocks="));
    Serial.print(session->plannedBlocks);
    Serial.print(F(", received="));
    Serial.print(session->receivedBlocks);
    Serial.print(F(", confirmed="));
    Serial.print(session->confirmedBlocks);
    Serial.print(F(", stop_reason="));
    Serial.print(readStopName(session->stopReason));
    Serial.print(F(", end="));
    Serial.print(readEndName(session->end));
    Serial.print(F(", carried="));
    Serial.print(session->carried);
    Serial.print(F(", spi_call_us="));
    Serial.print(session->spiUs);
    Serial.print(F(", crc_cpu_us="));
    Serial.print(session->crcUs);
    Serial.print(F(", wait_wall_us="));
    Serial.print(session->waitWallUs);
    Serial.print(F(", wait_spi_us="));
    Serial.print(session->waitSpiUs);
    Serial.print(F(", spi_irq_count="));
    Serial.print(session->interrupts);
    Serial.println();
}

static void printReadSpiTrace()
{
    const sdcardReadTrace_t *trace = benchmarkReadTraceGet();
    uint32_t waitNonSpi = 0;
    for (unsigned phase = SDCARD_READ_WAIT_TOKEN; phase < SDCARD_READ_WAIT_COUNT; phase++) {
        if (trace->waitWallUs[phase] >= trace->waitSpiUs[phase]) {
            waitNonSpi += trace->waitWallUs[phase] - trace->waitSpiUs[phase];
        }
    }
    Serial.print(F("Read SPI commands: cmd17_attempts="));
    Serial.print(trace->cmd17Attempts);
    Serial.print(F(", cmd17_accepted="));
    Serial.print(trace->cmd17Accepted);
    Serial.print(F(", cmd18_attempts="));
    Serial.print(trace->cmd18Attempts);
    Serial.print(F(", cmd18_accepted="));
    Serial.print(trace->cmd18Accepted);
    Serial.print(F(", cmd12_attempts="));
    Serial.print(trace->cmd12Attempts);
    Serial.print(F(", cmd12_accepted="));
    Serial.print(trace->cmd12Accepted);
    Serial.print(F(", stop_completions="));
    Serial.print(trace->stopCompletions);
    Serial.print(F(", stop_errors="));
    Serial.print(trace->stopErrors);
    Serial.println();
    Serial.print(F("Read SPI blocks: cmd18_received="));
    Serial.print(trace->multipleReceived);
    Serial.print(F(", cmd18_confirmed="));
    Serial.print(trace->multipleConfirmed);
    Serial.print(F(", cmd17_received="));
    Serial.print(trace->singleReceived);
    Serial.print(F(", cmd17_confirmed="));
    Serial.print(trace->singleConfirmed);
    Serial.print(F(", failed="));
    Serial.print(trace->failedBlocks);
    Serial.print(F(", crc_errors="));
    Serial.print(trace->crcFailures);
    Serial.println();
    Serial.print(F("Read SPI time: spi_call_us="));
    Serial.print(trace->spiUs);
    Serial.print(F(", read_payload_us="));
    Serial.print(trace->payloadUs);
    Serial.print(F(", control_spi_us="));
    Serial.print(trace->spiUs - trace->payloadUs);
    Serial.print(F(", crc_cpu_us="));
    Serial.print(trace->crcUs);
    Serial.print(F(", normalize_us="));
    Serial.print(trace->normalizeUs);
    Serial.print(F(", restore_8bit_us="));
    Serial.print(trace->restoreUs);
    Serial.print(F(", finalize_cpu_us="));
    Serial.print(trace->finalizeUs);
    Serial.print(F(", wait_non_spi_us="));
    Serial.print(waitNonSpi);
    Serial.print(F(", spi_bytes="));
    Serial.print(trace->spiBytes);
    Serial.print(F(", spi_irq_count="));
    Serial.print(trace->interrupts);
    Serial.print(F(", elapsed_us="));
    Serial.print(trace->elapsedUs);
    uint32_t accounted = trace->spiUs + trace->crcUs + trace->finalizeUs + waitNonSpi;
    Serial.print(F(", other_us="));
    Serial.print(trace->elapsedUs >= accounted ? trace->elapsedUs - accounted : 0);
    Serial.println();
    for (unsigned phase = SDCARD_READ_WAIT_TOKEN; phase < SDCARD_READ_WAIT_COUNT; phase++) {
        uint32_t wall = trace->waitWallUs[phase];
        uint32_t spi = trace->waitSpiUs[phase];
        Serial.print(F("Read card wait: phase="));
        Serial.print(phase == SDCARD_READ_WAIT_TOKEN ? F("read_token") : F("read_stop_busy"));
        Serial.print(F(", wall_us="));
        Serial.print(wall);
        Serial.print(F(", spi_us="));
        Serial.print(spi);
        Serial.print(F(", non_spi_us="));
        Serial.println(wall >= spi ? wall - spi : 0);
    }
    Serial.print(F("Read CMD18 totals: finished="));
    Serial.print(trace->finishedSessions);
    Serial.print(F(", aborted="));
    Serial.print(trace->abortedSessions);
    Serial.print(F(", min_confirmed="));
    Serial.print(trace->minimumBlocks);
    Serial.print(F(", max_confirmed="));
    Serial.print(trace->maximumBlocks);
    Serial.print(F(", avg_confirmed="));
    uint32_t closed = trace->multipleConfirmed - (trace->hasOpenSession ? trace->openSession.confirmedBlocks : 0);
    Serial.print(trace->finishedSessions ? static_cast<double>(closed) / trace->finishedSessions : 0.0, 2);
    Serial.print(F(", dropped_sessions="));
    Serial.println(trace->droppedSessions);
    for (unsigned bucket = 0; bucket < SDCARD_READ_TRACE_EXACT_BLOCK_BINS + 2; bucket++) {
        if (trace->blockHistogram[bucket]) {
            Serial.print(F("Read CMD18 distribution: confirmed_blocks="));
            Serial.print(bucket);
            if (bucket == SDCARD_READ_TRACE_EXACT_BLOCK_BINS + 1) {
                Serial.print('+');
            }
            Serial.print(F(", sessions="));
            Serial.println(trace->blockHistogram[bucket]);
        }
    }
    for (uint16_t index = 0; index < trace->sessionCount; index++) {
        printReadSession(&trace->sessions[index], index);
    }
    if (trace->hasOpenSession) {
        printReadSession(&trace->openSession, trace->finishedSessions);
    }
    Serial.println(F("Read wait wall overlaps SPI; finalize includes normalization/8-bit restore; other excludes these totals."));
}

static void printReadMaximum(uint32_t index)
{
    if (index == UINT32_MAX) {
        Serial.println(F("Max read latency: no measured samples"));
        return;
    }
    Serial.print(F("Max read latency: index="));
    Serial.print(index);
    Serial.print(F(", offset="));
    Serial.print(index * BENCH_BUFFER_SIZE);
    Serial.println(F(" bytes (index and offset are zero-based)"));
}

static void printWriteSpiTrace()
{
    const sdcardWriteTrace_t *trace = benchmarkWriteTraceGet();
    uint32_t waitNonSpi = 0;
    for (uint8_t phase = SDCARD_WRITE_WAIT_RESPONSE; phase < SDCARD_WRITE_WAIT_COUNT; phase++) {
        if (trace->waitWallUs[phase] >= trace->waitSpiUs[phase]) {
            waitNonSpi += trace->waitWallUs[phase] - trace->waitSpiUs[phase];
        }
    }
    Serial.print(F("Write SPI commands: cmd25_attempts="));
    Serial.print(trace->cmd25Attempts);
    Serial.print(F(", cmd25_accepted="));
    Serial.print(trace->cmd25Accepted);
    Serial.print(F(", stop_tokens="));
    Serial.print(trace->stopTokens);
    Serial.print(F(", stop_completions="));
    Serial.print(trace->stopCompletions);
    Serial.print(F(", aborted="));
    Serial.print(trace->abortedSessions);
    Serial.print(F(", cmd24_attempts="));
    Serial.print(trace->cmd24Attempts);
    Serial.print(F(", cmd24_accepted="));
    Serial.println(trace->cmd24Accepted);
    Serial.print(F("Write SPI blocks: cmd25_sent="));
    Serial.print(trace->cmd25SentBlocks);
    Serial.print(F(", cmd25_confirmed="));
    Serial.print(trace->cmd25ConfirmedBlocks);
    Serial.print(F(", cmd24_sent="));
    Serial.print(trace->cmd24SentBlocks);
    Serial.print(F(", cmd24_confirmed="));
    Serial.print(trace->cmd24ConfirmedBlocks);
    Serial.print(F(", failed="));
    Serial.println(trace->failedBlocks);
    Serial.print(F("Write SPI time: spi_call_us="));
    Serial.print(trace->spiUs);
    Serial.print(F(", spi_bytes="));
    Serial.print(trace->spiBytes);
    Serial.print(F(", write_payload_us="));
    Serial.print(trace->writePayloadUs);
    Serial.print(F(", read_payload_us="));
    Serial.print(trace->readPayloadUs);
    Serial.print(F(", control_spi_us="));
    Serial.print(trace->spiUs - trace->writePayloadUs - trace->readPayloadUs);
    Serial.print(F(", crc_cpu_us="));
    Serial.print(trace->crcUs);
    Serial.print(F(", wait_non_spi_us="));
    Serial.print(waitNonSpi);
    Serial.print(F(", elapsed_us="));
    Serial.print(trace->elapsedUs);
    Serial.print(F(", other_us="));
    uint32_t accounted = trace->spiUs + trace->crcUs + waitNonSpi;
    Serial.println(trace->elapsedUs >= accounted ? trace->elapsedUs - accounted : 0);
    for (uint8_t phase = SDCARD_WRITE_WAIT_RESPONSE; phase < SDCARD_WRITE_WAIT_COUNT; phase++) {
        uint32_t wall = trace->waitWallUs[phase];
        uint32_t spi = trace->waitSpiUs[phase];
        Serial.print(F("Write card wait: phase="));
        Serial.print(phase == SDCARD_WRITE_WAIT_RESPONSE ? F("data_response") :
            phase == SDCARD_WRITE_WAIT_PROGRAM ? F("program_busy") :
            phase == SDCARD_WRITE_WAIT_STOP ? F("stop_busy") :
            phase == SDCARD_WRITE_WAIT_READ_TOKEN ? F("read_token") : F("read_stop_busy"));
        Serial.print(F(", wall_us="));
        Serial.print(wall);
        Serial.print(F(", spi_us="));
        Serial.print(spi);
        Serial.print(F(", non_spi_us="));
        Serial.println(wall >= spi ? wall - spi : 0);
    }
    Serial.print(F("Write CMD25 totals: finished="));
    Serial.print(trace->finishedSessions);
    Serial.print(F(", min_confirmed="));
    Serial.print(trace->minimumBlocks);
    Serial.print(F(", max_confirmed="));
    Serial.print(trace->maximumBlocks);
    Serial.print(F(", avg_confirmed="));
    uint32_t closedBlocks = trace->cmd25ConfirmedBlocks -
        (trace->hasOpenSession ? trace->openSession.confirmedBlocks : 0);
    Serial.print(trace->finishedSessions ? static_cast<double>(closedBlocks) / trace->finishedSessions : 0.0, 2);
    Serial.print(F(", dropped_sessions="));
    Serial.println(trace->droppedSessions);
    for (unsigned bucket = 0; bucket < SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS + 2; bucket++) {
        if (!trace->blockHistogram[bucket]) {
            continue;
        }
        Serial.print(F("Write CMD25 distribution: confirmed_blocks="));
        Serial.print(bucket);
        if (bucket == SDCARD_WRITE_TRACE_EXACT_BLOCK_BINS + 1) {
            Serial.print(F("+"));
        }
        Serial.print(F(", sessions="));
        Serial.println(trace->blockHistogram[bucket]);
    }
    for (uint16_t index = 0; index < trace->sessionCount; index++) {
        printWriteSession(&trace->sessions[index], index);
    }
    if (trace->hasOpenSession) {
        printWriteSession(&trace->openSession, trace->finishedSessions);
    }
    Serial.println(F("SPI timings include port overhead; wait wall overlaps SPI, non_spi includes time between polls."));
}

static void printFindTrace()
{
    const afatfsFindTrace_t *trace = afatfs_findTraceGet();
    Serial.print(F("Find-free bitmap pass: hits="));
    Serial.print(trace->bitmapHits);
    Serial.print(F(", miss_attempts="));
    Serial.print(trace->bitmapMisses);
    Serial.print(F(", pending_retries="));
    Serial.print(trace->bitmapPending);
    Serial.print(F(", evictions="));
    Serial.print(trace->bitmapEvictions);
    Serial.print(F(", accepted_writes="));
    Serial.print(trace->findWrites);
    Serial.print(F(", completed_writes="));
    Serial.print(trace->findWriteCompletions);
    Serial.print(F(", failed_writes="));
    Serial.println(trace->findWriteFailures);
    if (trace->previousEviction) {
        Serial.print(F("Bitmap last eviction before 3 MiB: sector="));
        Serial.print(trace->previousEvictedSector);
        Serial.print(F(", replaced_by="));
        Serial.println(trace->previousReplacementSector);
        printFindEviction(&trace->previousEvictionDetail);
    }
    if (trace->windowEviction) {
        Serial.println(F("Bitmap last eviction inside 3 MiB request:"));
        printFindEviction(&trace->windowLastEvictionDetail);
    }
    Serial.print(F("Find-free search window: start_cluster="));
    Serial.print(trace->searchStartCluster);
    Serial.print(F(", hint="));
    Serial.print(trace->searchHint);
    Serial.print(F(", offset="));
    Serial.print(trace->searchOffset);
    Serial.print(F(", previous_cluster="));
    Serial.print(trace->searchPreviousCluster);
    Serial.print(F(", calls="));
    Serial.print(trace->searchCalls);
    Serial.print(F(", checks="));
    Serial.print(trace->searchChecks);
    Serial.print(F(", first_checked="));
    Serial.print(trace->searchFirstCheckedCluster);
    Serial.print(F(", last_checked="));
    Serial.print(trace->searchLastCheckedCluster);
    Serial.print(F(", min_cluster="));
    Serial.print(trace->searchMinCluster);
    Serial.print(F(", max_cluster="));
    Serial.print(trace->searchMaxCluster);
    Serial.print(F(", occupied_checks="));
    Serial.print(trace->searchOccupiedChecks);
    Serial.print(F(", free_checks="));
    Serial.print(trace->searchFreeChecks);
    Serial.print(F(", pending="));
    Serial.print(trace->searchPending);
    Serial.print(F(", budget_yields="));
    Serial.print(trace->searchBudgetYields);
    Serial.print(F(", found="));
    Serial.print(trace->searchFound);
    Serial.print(F(", errors="));
    Serial.print(trace->searchErrors);
    Serial.print(F(", heap_start="));
    Serial.print(trace->clusterStartSector);
    Serial.print(F(", sectors_per_cluster="));
    Serial.print(trace->sectorsPerCluster);
    Serial.print(F(", read_enabled="));
    Serial.print(trace->searchRead);
    Serial.print(F(", write_enabled="));
    Serial.println(trace->searchWrite);
    for (uint16_t index = 0; index < trace->rangeCount; index++) {
        const afatfsFindTraceRange_t *range = &trace->ranges[index];
        Serial.print(F("Find-free cluster range: first="));
        Serial.print(range->firstCluster);
        Serial.print(F(", last="));
        Serial.print(range->lastCluster);
        Serial.print(F(", allocated="));
        Serial.print(range->allocated);
        Serial.print(F(", checks="));
        Serial.print(range->checks);
        Serial.print(F(", bitmap_sector="));
        Serial.println(range->bitmapSector);
    }
    Serial.print(F("Find-free unrecorded cluster checks: "));
    Serial.println(trace->droppedRangeChecks);
    Serial.println(F("Find-free events: 3 MiB request; sectors are physical LBAs; writes are accepted submissions."));
    for (uint16_t index = 0; index < trace->eventCount; index++) {
        const afatfsFindTraceEvent_t *event = &trace->events[index];
        Serial.print(F("Find-free event: "));
        switch (event->type) {
            case AFATFS_FIND_TRACE_BITMAP_HIT:
                Serial.print(F("bitmap_hit"));
                break;
            case AFATFS_FIND_TRACE_BITMAP_MISS:
                Serial.print(F("bitmap_miss_attempt"));
                break;
            case AFATFS_FIND_TRACE_BITMAP_PENDING:
                Serial.print(F("bitmap_read_pending"));
                break;
            case AFATFS_FIND_TRACE_BITMAP_EVICT:
                Serial.print(F("bitmap_evicted"));
                break;
            case AFATFS_FIND_TRACE_WRITE_COMPLETE:
                Serial.print(F("write_completed"));
                break;
            case AFATFS_FIND_TRACE_WRITE_FAILED:
                Serial.print(F("write_failed"));
                break;
            case AFATFS_FIND_TRACE_WRITE_IN_FLIGHT:
                Serial.print(F("write_in_flight_at_start"));
                break;
            default:
                Serial.print(F("write_accepted"));
                break;
        }
        Serial.print(F(", sector="));
        Serial.print(event->sector);
        Serial.print(F(", repeat="));
        Serial.print(event->count);
        if (event->type == AFATFS_FIND_TRACE_BITMAP_EVICT) {
            Serial.print(F(", replaced_by="));
            Serial.print(event->replacement);
        } else if (event->type >= AFATFS_FIND_TRACE_WRITE) {
            Serial.print(F(", region="));
            switch (event->kind) {
                case AFATFS_FIND_TRACE_REGION_BITMAP:
                    Serial.print(F("bitmap"));
                    break;
                case AFATFS_FIND_TRACE_REGION_FAT:
                    Serial.print(F("fat"));
                    break;
                case AFATFS_FIND_TRACE_REGION_HEAP:
                    Serial.print(F("heap"));
                    break;
                case AFATFS_FIND_TRACE_REGION_JOURNAL:
                    Serial.print(F("journal"));
                    break;
                default:
                    Serial.print(F("reserved"));
                    break;
            }
        }
        Serial.println();
    }
    Serial.print(F("Find-free dropped events: "));
    Serial.println(trace->droppedEvents);
}

#endif

