// Filesystem/latency diagnostics adapted from asyncfatfs/examples/sd_benchmark/benchmark_trace.inc.
// See LICENSE.asyncfatfs; the transport-specific report is SDIO native.
#ifdef AFATFS_DEBUG
// Sample every debug write to preserve the diagnostic of the measured maximum.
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
    uint32_t writeCalls;
    uint32_t pollCalls;
    uint32_t maximumWriteUs;
    uint32_t maximumPollUs;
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
    Serial.println(F("Cache states: 0=empty 1=sync 2=reading 3=writing 4=dirty; flags: R1 W2 LOCK4 DISCARD8 RETAIN16 META32 PAYLOAD64 FULL128"));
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


#include "benchmark_sdio_trace.inc"
#endif
