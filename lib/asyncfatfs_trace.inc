// Private cache/bitmap trace; included here to retain access to internal state.
// This is an implementation fragment, not a standalone translation unit.
#ifdef AFATFS_DEBUG
static struct {
    afatfsFindTrace_t trace;
    uint32_t lastEvictedSector;
    uint32_t lastReplacementSector;
    uint32_t bitmapRequestSector;
    afatfsFindTraceEviction_t lastEvictionDetail;
    uint8_t requestFlags;
    bool active : 1;
    bool capture : 1;
    bool lastEviction : 1;
    bool bitmapRequest : 1;
    bool bitmapSlots[AFATFS_NUM_CACHE_SECTORS];
} afatfsFindStudy;
static void afatfs_findTraceEvent(uint8_t type, uint32_t sector, uint32_t replacement, uint8_t kind);
static uint8_t afatfs_findTraceRegion(int cacheIndex);

void afatfs_findTraceBegin(void)
{
    memset(&afatfsFindStudy, 0, sizeof(afatfsFindStudy));
    afatfsFindStudy.active = true;
}

void afatfs_findTraceCapture(bool enabled)
{
    afatfsFindStudy.capture = enabled;
    if (enabled) {
        afatfsFindStudy.trace.previousEviction = afatfsFindStudy.lastEviction;
        afatfsFindStudy.trace.previousEvictedSector = afatfsFindStudy.lastEvictedSector;
        afatfsFindStudy.trace.previousReplacementSector = afatfsFindStudy.lastReplacementSector;
        afatfsFindStudy.trace.previousEvictionDetail = afatfsFindStudy.lastEvictionDetail;
        afatfsFindStudy.trace.clusterStartSector = afatfs.clusterStartSector;
        afatfsFindStudy.trace.sectorsPerCluster = afatfs.sectorsPerCluster;
        for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
            if (afatfs.cacheDescriptor[index].state == AFATFS_CACHE_STATE_WRITING) {
                afatfs_findTraceEvent(AFATFS_FIND_TRACE_WRITE_IN_FLIGHT,
                    afatfs.cacheDescriptor[index].sectorIndex, 0, afatfs_findTraceRegion(index));
            }
        }
    }
}

const afatfsFindTrace_t *afatfs_findTraceGet(void)
{
    return &afatfsFindStudy.trace;
}

static bool afatfs_findTraceSearching(void)
{
#ifdef ASYNCFS_ENABLE_EXFAT
    if (afatfsFindStudy.active && afatfs.fileSystemType == FAT_FILESYSTEM_TYPE_EXFAT) {
        for (unsigned index = 0; index < AFATFS_MAX_OPEN_FILES; index++) {
            const afatfsFile_t *file = &afatfs.openFiles[index];
            if ((file->operation.active == AFATFS_FILE_OPERATION_APPEND_FREE_CLUSTER ||
                    file->operation.active == AFATFS_FILE_OPERATION_EXTEND_SUBDIRECTORY) &&
                file->operation.state.appendFreeCluster.phase == AFATFS_APPEND_FREE_CLUSTER_PHASE_FIND_FREESPACE) {
                return true;
            }
        }
    }
#endif
    return false;
}

static void afatfs_findTraceEvent(uint8_t type, uint32_t sector, uint32_t replacement, uint8_t kind)
{
    if (!afatfsFindStudy.capture) {
        return;
    }
    afatfsFindTrace_t *trace = &afatfsFindStudy.trace;
    if (trace->eventCount) {
        afatfsFindTraceEvent_t *previous = &trace->events[trace->eventCount - 1];
        if (previous->type == type && previous->sector == sector &&
            previous->replacement == replacement && previous->kind == kind) {
            previous->count++;
            return;
        }
    }
    if (trace->eventCount == AFATFS_FIND_TRACE_EVENT_CAPACITY) {
        trace->droppedEvents++;
        return;
    }
    afatfsFindTraceEvent_t *event = &trace->events[trace->eventCount++];
    event->type = type;
    event->sector = sector;
    event->replacement = replacement;
    event->kind = kind;
    event->count = 1;
}

static uint8_t afatfs_findTraceRegion(int cacheIndex)
{
    uint32_t sector = afatfs.cacheDescriptor[cacheIndex].sectorIndex;
    if (afatfsFindStudy.bitmapSlots[cacheIndex]) {
        return AFATFS_FIND_TRACE_REGION_BITMAP;
    }
    if (sector >= afatfs.fatStartSector && sector - afatfs.fatStartSector < afatfs.fatSectors) {
        return AFATFS_FIND_TRACE_REGION_FAT;
    }
    return sector >= afatfs.clusterStartSector ? AFATFS_FIND_TRACE_REGION_HEAP : AFATFS_FIND_TRACE_REGION_RESERVED;
}

static void afatfs_findTraceAccepted(uint32_t sector, uint8_t kind, bool completed)
{
    if (!afatfs_findTraceSearching()) {
        return;
    }
    afatfsFindStudy.trace.findWrites++;
    afatfs_findTraceEvent(AFATFS_FIND_TRACE_WRITE, sector, 0, kind);
    if (completed) {
        afatfsFindStudy.trace.findWriteCompletions++;
        afatfs_findTraceEvent(AFATFS_FIND_TRACE_WRITE_COMPLETE, sector, 0, kind);
    }
}

static void afatfs_findTraceWrite(int cacheIndex, bool completed)
{
    afatfs_findTraceAccepted(afatfs.cacheDescriptor[cacheIndex].sectorIndex,
        afatfs_findTraceRegion(cacheIndex), completed);
}

static void afatfs_findTraceReplace(int cacheIndex, uint32_t replacement)
{
    if (!afatfsFindStudy.active) {
        return;
    }
    const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[cacheIndex];
    if (afatfsFindStudy.bitmapSlots[cacheIndex] && entry->state != AFATFS_CACHE_STATE_EMPTY) {
        afatfsFindStudy.trace.bitmapEvictions++;
        afatfsFindStudy.lastEviction = true;
        afatfsFindStudy.lastEvictedSector = entry->sectorIndex;
        afatfsFindStudy.lastReplacementSector = replacement;
        afatfsFindTraceEviction_t *detail = &afatfsFindStudy.lastEvictionDetail;
        memset(detail, 0, sizeof(*detail));
        detail->replacement = replacement;
        detail->victimIndex = cacheIndex;
        detail->requestFlags = afatfsFindStudy.requestFlags;
        detail->cacheTimer = afatfs.cacheTimer;
        detail->dirtyEntries = afatfs.cacheDirtyEntries;
        detail->flushInProgress = afatfs.cacheFlushInProgress;
        for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
            const afatfsCacheBlockDescriptor_t *source = &afatfs.cacheDescriptor[index];
            afatfsFindTraceCache_t *destination = &detail->cache[index];
            destination->sector = source->sectorIndex;
            destination->accessTimestamp = source->accessTimestamp;
            destination->writeTimestamp = source->writeTimestamp;
            destination->state = source->state;
            destination->retainCount = source->retainCount;
            destination->locked = source->locked;
            destination->discardable = source->discardable;
            destination->bitmap = afatfsFindStudy.bitmapSlots[index];
            if (source->state == AFATFS_CACHE_STATE_DIRTY && !source->locked && source->discardable) {
                detail->releasedDirty++;
            }
        }
        for (unsigned index = 0; index < AFATFS_MAX_OPEN_FILES; index++) {
            const afatfsFile_t *file = &afatfs.openFiles[index];
            if (file->type == AFATFS_FILE_TYPE_NORMAL && file->cursorCluster >= FAT_SMALLEST_LEGAL_CLUSTER_NUMBER &&
                file->cursorCluster - FAT_SMALLEST_LEGAL_CLUSTER_NUMBER < afatfs.numClusters &&
                afatfs.clusterStartSector + (file->cursorCluster - FAT_SMALLEST_LEGAL_CLUSTER_NUMBER) *
                    afatfs.sectorsPerCluster +
                    (file->cursorOffset / FAT_SUPPORTED_SECTOR_SIZE) % afatfs.sectorsPerCluster == replacement) {
                detail->writerMatched = true;
                detail->writerOffset = file->cursorOffset;
                detail->writerCluster = file->cursorCluster;
                detail->writerRead = (file->mode & AFATFS_FILE_MODE_READ) != 0;
                detail->writerWrite = (file->mode & AFATFS_FILE_MODE_WRITE) != 0;
                break;
            }
        }
        if (afatfsFindStudy.capture) {
            afatfsFindStudy.trace.windowEviction = true;
            afatfsFindStudy.trace.windowLastEvictionDetail = *detail;
        }
        afatfs_findTraceEvent(AFATFS_FIND_TRACE_BITMAP_EVICT, entry->sectorIndex, replacement, 0);
    }
    afatfsFindStudy.bitmapSlots[cacheIndex] =
        afatfsFindStudy.bitmapRequest && replacement == afatfsFindStudy.bitmapRequestSector;
}

#ifdef ASYNCFS_ENABLE_EXFAT
static void afatfs_findTraceScanStart(uint32_t cluster)
{
    if (!afatfsFindStudy.capture || !afatfs_findTraceSearching()) {
        return;
    }
    afatfsFindTrace_t *trace = &afatfsFindStudy.trace;
    if (!trace->searchCalls) {
        trace->searchStartCluster = cluster;
        trace->searchHint = afatfs.lastClusterAllocated;
        if (afatfs.allocationOwner) {
            trace->searchOffset = afatfs.allocationOwner->cursorOffset;
            trace->searchPreviousCluster = afatfs.allocationOwner->operation.state.appendFreeCluster.previousCluster;
            trace->searchRead = (afatfs.allocationOwner->mode & AFATFS_FILE_MODE_READ) != 0;
            trace->searchWrite = (afatfs.allocationOwner->mode & AFATFS_FILE_MODE_WRITE) != 0;
        }
    }
    trace->searchCalls++;
}

static void afatfs_findTraceScanCheck(uint32_t cluster, bool allocated)
{
    if (!afatfsFindStudy.capture || !afatfs_findTraceSearching()) {
        return;
    }
    afatfsFindTrace_t *trace = &afatfsFindStudy.trace;
    if (!trace->searchChecks) {
        trace->searchFirstCheckedCluster = cluster;
        trace->searchMinCluster = cluster;
        trace->searchMaxCluster = cluster;
    }
    trace->searchLastCheckedCluster = cluster;
    trace->searchMinCluster = MIN(trace->searchMinCluster, cluster);
    trace->searchMaxCluster = MAX(trace->searchMaxCluster, cluster);
    trace->searchChecks++;
    if (allocated) {
        trace->searchOccupiedChecks++;
    } else {
        trace->searchFreeChecks++;
    }
    if (trace->rangeCount) {
        afatfsFindTraceRange_t *previous = &trace->ranges[trace->rangeCount - 1];
        if (previous->allocated == allocated && previous->bitmapSector == afatfsFindStudy.bitmapRequestSector &&
            (cluster == previous->lastCluster || cluster == previous->lastCluster + 1)) {
            previous->lastCluster = cluster;
            previous->checks++;
            return;
        }
    }
    if (trace->rangeCount == AFATFS_FIND_TRACE_RANGE_CAPACITY) {
        trace->droppedRangeChecks++;
        return;
    }
    afatfsFindTraceRange_t *range = &trace->ranges[trace->rangeCount++];
    range->firstCluster = cluster;
    range->lastCluster = cluster;
    range->checks = 1;
    range->bitmapSector = afatfsFindStudy.bitmapRequestSector;
    range->allocated = allocated;
}

static void afatfs_findTraceBitmap(uint32_t sector)
{
    if (!afatfsFindStudy.active) {
        return;
    }
    afatfsFindStudy.bitmapRequest = true;
    afatfsFindStudy.bitmapRequestSector = sector;
    uint8_t type = AFATFS_FIND_TRACE_BITMAP_MISS;
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (entry->sectorIndex == sector && entry->state != AFATFS_CACHE_STATE_EMPTY) {
            afatfsFindStudy.bitmapSlots[index] = true;
            type = entry->state == AFATFS_CACHE_STATE_READING
                ? AFATFS_FIND_TRACE_BITMAP_PENDING : AFATFS_FIND_TRACE_BITMAP_HIT;
            break;
        }
    }
    if (!afatfs_findTraceSearching()) {
        return;
    }
    switch (type) {
        case AFATFS_FIND_TRACE_BITMAP_HIT:
            afatfsFindStudy.trace.bitmapHits++;
            break;
        case AFATFS_FIND_TRACE_BITMAP_PENDING:
            afatfsFindStudy.trace.bitmapPending++;
            break;
        default:
            afatfsFindStudy.trace.bitmapMisses++;
            break;
    }
    afatfs_findTraceEvent(type, sector, 0, 0);
}
#endif
#endif
