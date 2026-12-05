// Private phase sampling; included after the helpers it observes.
// This is an implementation fragment, not a standalone translation unit.
#ifdef AFATFS_DEBUG
// Diagnostic only: observe pending phases without advancing them or claiming
// that their elapsed time is CPU time. Card waits may overlap these phases.
bool afatfs_metadataOperationPending(afatfsFilePtr_t file)
{
    if (file && file->type != AFATFS_FILE_TYPE_NONE && file->operation.active != AFATFS_FILE_OPERATION_NONE) {
        return true;
    }
#ifdef AFATFS_HAS_JOURNAL_ENGINE
    return afatfs.journal.ready && afatfs.journal.phase != AFATFS_JOURNAL_IDLE;
#else
    return false;
#endif
}

#ifdef ASYNCFS_ENABLE_EXFAT
// Observe existing ownership only: do not touch LRU timestamps, allocate a
// cache page, start I/O or advance the search. Intervals are sampled occupancy,
// not exclusive CPU time; a card wait may overlap the reported flush/read.
static uint8_t afatfs_findFreeDiagnosticPhase(const afatfsFile_t *file)
{
    if (afatfs.journal.blockAllocation || (afatfs.allocationOwner && afatfs.allocationOwner != file)) {
        return AFATFS_WRITE_PHASE_ALLOC_FIND;
    }
    uint32_t cluster = file->operation.state.appendFreeCluster.searchCluster;
    if (!afatfs_exfatValidCluster(cluster)) {
        return AFATFS_WRITE_PHASE_ALLOC_FIND;
    }
    uint32_t offset = (cluster - FAT_SMALLEST_LEGAL_CLUSTER_NUMBER) / 8;
    uint32_t target = offset / afatfs_clusterSize();
    uint32_t cursor = afatfs.bitmapCursorCluster;
    uint32_t cursorIndex = afatfs.bitmapCursorIndex;
    if (!cursor || target < cursorIndex) {
        cursor = afatfs.bitmapCluster;
        cursorIndex = 0;
    }
    // A fragmented bitmap needs its own FAT walk. Keep it separate rather
    // than attributing that dependency to scanning bitmap bits or bitmap I/O.
    if (cursorIndex < target) {
        return AFATFS_WRITE_PHASE_FIND_BITMAP_CHAIN;
    }
    LBA_t sector = afatfs_fileClusterToPhysical(cursor,
        (offset % afatfs_clusterSize()) / FAT_SUPPORTED_SECTOR_SIZE);
    bool reusable = false;
    bool preferred = false;
    bool pendingReusableData = false;
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (entry->sectorIndex == sector && entry->state != AFATFS_CACHE_STATE_EMPTY) {
            return entry->state == AFATFS_CACHE_STATE_READING
                ? AFATFS_WRITE_PHASE_FIND_BITMAP_READ : AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN;
        }
        if (entry->state == AFATFS_CACHE_STATE_EMPTY) {
            reusable = true;
            preferred = true;
        } else if (entry->state == AFATFS_CACHE_STATE_IN_SYNC && !entry->locked && !entry->retainCount) {
            reusable = true;
            preferred |= entry->discardable;
        } else if ((entry->state == AFATFS_CACHE_STATE_DIRTY || entry->state == AFATFS_CACHE_STATE_WRITING) &&
            !entry->locked && !entry->retainCount && entry->discardable) {
            pendingReusableData = true;
        }
    }
    if (afatfs.cacheFlushInProgress) {
        return AFATFS_WRITE_PHASE_FIND_CACHE_FLUSH;
    }
    if (!reusable || (!preferred && pendingReusableData)) {
        return AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE;
    }
    // Includes waiting to submit the missing page, not only an active read.
    return AFATFS_WRITE_PHASE_FIND_BITMAP_READ;
}
#endif

uint8_t afatfs_writeDiagnosticPhase(afatfsFilePtr_t file)
{
#ifdef AFATFS_HAS_JOURNAL_ENGINE
    if (afatfs.journal.ready) {
        switch (afatfs.journal.phase) {
            case AFATFS_JOURNAL_START:
                return AFATFS_WRITE_PHASE_JOURNAL_START;
            case AFATFS_JOURNAL_INDEX_READ:
                return AFATFS_WRITE_PHASE_JOURNAL_INDEX_READ;
            case AFATFS_JOURNAL_IMAGE_WRITE:
                return AFATFS_WRITE_PHASE_JOURNAL_IMAGE_WRITE;
            case AFATFS_JOURNAL_RECORD_WRITE:
                return AFATFS_WRITE_PHASE_JOURNAL_RECORD_WRITE;
            case AFATFS_JOURNAL_RECORD_HEADER:
                return AFATFS_WRITE_PHASE_JOURNAL_RECORD_HEADER;
            case AFATFS_JOURNAL_CAPTURE_DONE:
                return AFATFS_WRITE_PHASE_JOURNAL_CAPTURE_DONE;
            case AFATFS_JOURNAL_COMMIT:
                return AFATFS_WRITE_PHASE_JOURNAL_COMMIT;
            case AFATFS_JOURNAL_ERROR:
                return AFATFS_WRITE_PHASE_JOURNAL_ERROR;
            default:
                break;
        }
    }
#endif
    if (!file || file->type == AFATFS_FILE_TYPE_NONE || file->operation.active == AFATFS_FILE_OPERATION_NONE) {
        return AFATFS_WRITE_PHASE_NONE;
    }
    if (file->operation.active == AFATFS_FILE_OPERATION_APPEND_FREE_CLUSTER ||
        file->operation.active == AFATFS_FILE_OPERATION_EXTEND_SUBDIRECTORY) {
        switch (file->operation.state.appendFreeCluster.phase) {
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_FIND_FREESPACE:
#ifdef ASYNCFS_ENABLE_EXFAT
                if (afatfs.fileSystemType == FAT_FILESYSTEM_TYPE_EXFAT) {
                    return afatfs_findFreeDiagnosticPhase(file);
                }
#endif
                return AFATFS_WRITE_PHASE_ALLOC_FIND;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_BITMAP:
                return AFATFS_WRITE_PHASE_ALLOC_BITMAP;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_CONVERT_CHAIN:
                return AFATFS_WRITE_PHASE_ALLOC_CONVERT_CHAIN;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_ZERO_DIRECTORY:
                return AFATFS_WRITE_PHASE_ALLOC_ZERO_DIRECTORY;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_FAT_DURABLE:
                return AFATFS_WRITE_PHASE_ALLOC_FAT_DURABLE;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_BITMAP_DURABLE:
                return AFATFS_WRITE_PHASE_ALLOC_BITMAP_DURABLE;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_UPDATE_FAT1:
                return AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT1;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_NEW_CLUSTER_DURABLE:
                return AFATFS_WRITE_PHASE_ALLOC_NEW_CLUSTER_DURABLE;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_UPDATE_FAT2:
                return AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT2;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_UPDATE_FILE_DIRECTORY:
                return AFATFS_WRITE_PHASE_ALLOC_UPDATE_DIRECTORY;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_COMPLETE:
                return AFATFS_WRITE_PHASE_ALLOC_COMPLETE;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_FAILURE:
                return AFATFS_WRITE_PHASE_ALLOC_FAILURE;
#ifdef AFATFS_PIPELINE_ALLOCATION
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_BATCH_FIND:
                return AFATFS_WRITE_PHASE_ALLOC_BATCH_FIND;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_BATCH_LINKS:
                return AFATFS_WRITE_PHASE_ALLOC_BATCH_LINKS;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_BATCH_MARK_DURABLE:
                return AFATFS_WRITE_PHASE_ALLOC_BATCH_DURABLE;
            case AFATFS_APPEND_FREE_CLUSTER_PHASE_COLLECT:
                return AFATFS_WRITE_PHASE_ALLOC_COLLECT;
#endif
            default:
                return AFATFS_WRITE_PHASE_FILE_OPERATION;
        }
    }
#ifdef AFATFS_USE_FREEFILE
    if (file->operation.active == AFATFS_FILE_OPERATION_APPEND_SUPERCLUSTER) {
        switch (file->operation.state.appendSupercluster.phase) {
            case AFATFS_APPEND_SUPERCLUSTER_PHASE_UPDATE_FAT:
                return AFATFS_WRITE_PHASE_SUPERCLUSTER_FAT;
            case AFATFS_APPEND_SUPERCLUSTER_PHASE_UPDATE_FILE_DIRECTORY:
                return AFATFS_WRITE_PHASE_SUPERCLUSTER_DIRECTORY;
            default:
                return AFATFS_WRITE_PHASE_SUPERCLUSTER_SETUP;
        }
    }
#endif
    return file->operation.active == AFATFS_FILE_OPERATION_SEEK ? AFATFS_WRITE_PHASE_FAT_CURSOR
                                                             : AFATFS_WRITE_PHASE_FILE_OPERATION;
}

#endif

