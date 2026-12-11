// Private AsyncFatFS vector-I/O policy, included after completion handlers.
// Group payload in timestamp order without crossing metadata durability barriers.
#define AFATFS_CACHE_FULL_OVERWRITE 128U
#define AFATFS_CACHE_IO_RETRY (-2)

// Read-ahead avoids replacing bitmap pages speculatively. Writes may reuse them.
static bool afatfs_cacheIoBitmapPage(const afatfsCacheBlockDescriptor_t *entry)
{
#ifdef ASYNCFS_ENABLE_EXFAT
    if (afatfs.fileSystemType == FAT_FILESYSTEM_TYPE_EXFAT &&
        entry->sectorIndex >= afatfs.clusterStartSector && afatfs.sectorsPerCluster) {
        uint32_t cluster = (entry->sectorIndex - afatfs.clusterStartSector) / afatfs.sectorsPerCluster + 2;
        return cluster == afatfs.bitmapCluster || cluster == afatfs.bitmapCursorCluster;
    }
#else
    (void)entry;
#endif
    return false;
}

// Prefer filling contiguous DMA windows over retaining clean metadata.
// Dirty, in-flight, locked and retained pages still belong to their owners.
static bool afatfs_cacheIoCanReplacePayloadSlot(const afatfsCacheBlockDescriptor_t *target)
{
    return !target->locked && !target->retainCount &&
        (target->state == AFATFS_CACHE_STATE_EMPTY || target->state == AFATFS_CACHE_STATE_IN_SYNC);
}

static int afatfs_cacheIoPayloadVictim(uint32_t sectorIndex, uint8_t sectorFlags)
{
#ifdef ASYNCFS_ENABLE_EXFAT
    if (afatfs.fileSystemType != FAT_FILESYSTEM_TYPE_EXFAT ||
        (sectorFlags & (AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD | AFATFS_CACHE_METADATA)) !=
            (AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD) ||
        (afatfs.numClusters && sectorIndex >= afatfs.clusterStartSector + afatfs.numClusters * afatfs.sectorsPerCluster)) {
        return -1;
    }
    int adjacent = -1;
    for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (entry->sectorIndex == sectorIndex) {
            return -1; // Existing sectors retain the original allocator path.
        }
        if (sectorIndex && entry->sectorIndex == sectorIndex - 1 &&
            entry->state == AFATFS_CACHE_STATE_DIRTY && !entry->locked &&
            entry->consecutiveEraseBlockCount != AFATFS_CACHE_CONTROL_WRITE) {
            adjacent = index + 1;
        }
    }
    if (adjacent >= 0 && adjacent < AFATFS_NUM_CACHE_SECTORS) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[adjacent];
        if (afatfs_cacheIoCanReplacePayloadSlot(entry)) {
            return adjacent;
        }
    }
    for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (afatfs_cacheIoCanReplacePayloadSlot(entry)) {
            return index;
        }
    }
#else
    (void)sectorIndex;
    (void)sectorFlags;
#endif
    return -1;
}

// Full-sector exFAT writes can discard an acknowledged old cache image. Map
// them to stable SRAM slots so successive eight-sector runs do not wrap in the
// middle of a DMA. Never move/copy data, or retire dirty/in-flight/owned pages.
static int afatfs_cacheIoPayloadSlot(uint32_t sectorIndex, uint8_t sectorFlags, int *duplicateIndex)
{
    *duplicateIndex = -1;
#ifdef ASYNCFS_ENABLE_EXFAT
    if (afatfs.fileSystemType == FAT_FILESYSTEM_TYPE_EXFAT &&
        (sectorFlags & (AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD | AFATFS_CACHE_METADATA | AFATFS_CACHE_FULL_OVERWRITE)) ==
            (AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD | AFATFS_CACHE_FULL_OVERWRITE) &&
        sectorIndex >= afatfs.clusterStartSector &&
        (!afatfs.numClusters || sectorIndex < afatfs.clusterStartSector + afatfs.numClusters * afatfs.sectorsPerCluster)) {
        int selected = (int)((sectorIndex - afatfs.clusterStartSector) % AFATFS_NUM_CACHE_SECTORS);
        int duplicate = -1;
        for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
            const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
            if (entry->sectorIndex != sectorIndex) {
                continue;
            }
            if (index == selected || duplicate >= 0 || entry->locked || entry->retainCount ||
                (entry->state != AFATFS_CACHE_STATE_EMPTY && entry->state != AFATFS_CACHE_STATE_IN_SYNC)) {
                return -1; // Existing dirty/owned pages always keep their identity.
            }
            duplicate = index;
        }
        const afatfsCacheBlockDescriptor_t *target = &afatfs.cacheDescriptor[selected];
        if (!target->locked && !target->retainCount) {
            if (afatfs_cacheIoCanReplacePayloadSlot(target)) {
                *duplicateIndex = duplicate;
                return selected;
            }
            if (target->state == AFATFS_CACHE_STATE_IN_SYNC) {
                return afatfs_cacheIoPayloadVictim(sectorIndex, sectorFlags);
            }
            // Let the original pressure/flush path drain older data or metadata
            // in timestamp order. Do not allocate a fragmented successor slot.
            return AFATFS_CACHE_IO_RETRY;
        }
        // A retained/locked slot may outlive this request. Fall back rather than
        // waiting forever or disturbing another file's buffer ownership.
    }
#endif
    return afatfs_cacheIoPayloadVictim(sectorIndex, sectorFlags);
}

#if defined(ASYNCFS_ENABLE_EXFAT) || defined(AFATFS_HAS_JOURNAL_ENGINE)
// Background-only gathering: give the application one poll to fill the next
// slots. An unchanged partial run is flushed on the very next poll. Explicit
// cache-pressure, allocation, fsync, close and journal barriers bypass this.
static bool afatfs_cacheIoDeferPayloadFlush(void)
{
#ifdef ASYNCFS_ENABLE_EXFAT
    static uint32_t previousStamp;
    static unsigned previousCount;
    unsigned limit = AFATFS_NUM_CACHE_SECTORS < AFATFS_CACHE_WRITE_WINDOW ?
        AFATFS_NUM_CACHE_SECTORS : AFATFS_CACHE_WRITE_WINDOW;
    if (afatfs.fileSystemType != FAT_FILESYSTEM_TYPE_EXFAT || limit < 2 || afatfs.cacheFlushInProgress) {
        previousCount = 0;
        return false;
    }
    unsigned count = 0;
    uint32_t latest = 0;
    for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (entry->state != AFATFS_CACHE_STATE_DIRTY) {
            continue;
        }
        if (entry->consecutiveEraseBlockCount == AFATFS_CACHE_CONTROL_WRITE) {
            previousCount = 0;
            return false; // Metadata is never delayed to collect payload.
        }
        if (!entry->locked) {
            count++;
            if (entry->writeTimestamp > latest) {
                latest = entry->writeTimestamp;
            }
        }
    }
    if (!count || count >= limit || (count == previousCount && latest == previousStamp)) {
        previousCount = 0;
        return false;
    }
    previousCount = count;
    previousStamp = latest;
    return true;
#else
    return false;
#endif
}
#endif

static bool afatfs_cacheIoFlushSectors(int cacheIndex)
{
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_WRITE_COUNT
    uint8_t *buffers[AFATFS_CACHE_WRITE_WINDOW];
    int indices[AFATFS_CACHE_WRITE_WINDOW];
    const afatfsCacheBlockDescriptor_t *first = &afatfs.cacheDescriptor[cacheIndex];
    if (first->consecutiveEraseBlockCount == AFATFS_CACHE_CONTROL_WRITE || first->locked ||
        first->state != AFATFS_CACHE_STATE_DIRTY) {
        return false;
    }
    uint32_t count = 1;
    uint32_t previousTime = first->writeTimestamp;
    buffers[0] = afatfs_cacheSectorGetMemory(cacheIndex);
    indices[0] = cacheIndex;
    while (count < AFATFS_CACHE_WRITE_WINDOW && count < AFATFS_NUM_CACHE_SECTORS &&
        count <= UINT32_MAX - first->sectorIndex) {
        int nextIndex = -1;
        for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
            const afatfsCacheBlockDescriptor_t *candidate = &afatfs.cacheDescriptor[index];
            if (candidate->state == AFATFS_CACHE_STATE_DIRTY && !candidate->locked &&
                candidate->writeTimestamp > previousTime &&
                (nextIndex < 0 || candidate->writeTimestamp < afatfs.cacheDescriptor[nextIndex].writeTimestamp)) {
                nextIndex = index;
            }
        }
        if (nextIndex < 0) {
            break;
        }
        const afatfsCacheBlockDescriptor_t *next = &afatfs.cacheDescriptor[nextIndex];
        if (next->sectorIndex != first->sectorIndex + count ||
            next->consecutiveEraseBlockCount == AFATFS_CACHE_CONTROL_WRITE) {
            break;
        }
        buffers[count] = afatfs_cacheSectorGetMemory(nextIndex);
        indices[count] = nextIndex;
        previousTime = next->writeTimestamp;
        count++;
    }
    if (count < 2) {
        return false;
    }
    sdcardOperationStatus_e status = sdcard_writeBlocks(first->sectorIndex, buffers, count,
        afatfs_sdcardWriteComplete, afatfs_mediaGeneration);
    if (status == SDCARD_OPERATION_IN_PROGRESS) {
        for (uint32_t index = 0; index < count; index++) {
#ifdef AFATFS_DEBUG
            afatfs_findTraceWrite(indices[index], false);
#endif
            afatfs_cacheSetState(&afatfs.cacheDescriptor[indices[index]], AFATFS_CACHE_STATE_WRITING);
            afatfs.cacheDirtyEntries--;
        }
        afatfs.cacheFlushInProgress = true;
    } else if (status != SDCARD_OPERATION_BUSY) {
        afatfs.lastError = AFATFS_ERROR_BACKEND_IO;
    }
    return true; // Busy and failure also preserve ownership for a later retry.
#else
    (void)cacheIndex;
    return false;
#endif
}

