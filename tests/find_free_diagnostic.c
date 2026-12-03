// Verify observational classification without permitting cache/LRU/I/O mutations.
#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main
#include "../lib/asyncfatfs.c"

static void expectPhase(afatfsFile_t *file, uint8_t expected)
{
    afatfs_t *snapshot = malloc(sizeof(afatfs));
    uint8_t *cacheSnapshot = malloc(FAT_SUPPORTED_SECTOR_SIZE * AFATFS_NUM_CACHE_SECTORS);
    assert(snapshot && cacheSnapshot);
    memcpy(snapshot, &afatfs, sizeof(afatfs));
    memcpy(cacheSnapshot, afatfs.cache, FAT_SUPPORTED_SECTOR_SIZE * AFATFS_NUM_CACHE_SECTORS);
    assert(afatfs_writeDiagnosticPhase(file) == expected);
    assert(!memcmp(snapshot, &afatfs, sizeof(afatfs)));
    assert(!memcmp(cacheSnapshot, afatfs.cache, FAT_SUPPORTED_SECTOR_SIZE * AFATFS_NUM_CACHE_SECTORS));
    free(cacheSnapshot);
    free(snapshot);
}

int main(void)
{
    memset(&afatfs, 0, sizeof(afatfs));
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_EXFAT;
    afatfs.sectorsPerCluster = 8;
    afatfs.numClusters = 65536;
    afatfs.clusterStartSector = 100;
    afatfs.bitmapCluster = 20;
    afatfs.bitmapCursorCluster = 20;
    afatfsFile_t *file = &afatfs.openFiles[0];
    file->type = AFATFS_FILE_TYPE_NORMAL;
    file->operation.active = AFATFS_FILE_OPERATION_APPEND_FREE_CLUSTER;
    file->operation.state.appendFreeCluster.phase = AFATFS_APPEND_FREE_CLUSTER_PHASE_FIND_FREESPACE;
    file->operation.state.appendFreeCluster.searchCluster = 2;

    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_READ);
    afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[0];
    entry->sectorIndex = afatfs_fileClusterToPhysical(20, 0);
    entry->state = AFATFS_CACHE_STATE_READING;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_READ);
    entry->state = AFATFS_CACHE_STATE_IN_SYNC;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN);
    afatfs.cacheFlushInProgress = true;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN);
    entry->state = AFATFS_CACHE_STATE_EMPTY;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_CACHE_FLUSH);
    afatfs.cacheFlushInProgress = false;

    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfs.cacheDescriptor[index].state = AFATFS_CACHE_STATE_IN_SYNC;
        afatfs.cacheDescriptor[index].sectorIndex = 1000 + index;
        afatfs.cacheDescriptor[index].locked = true;
    }
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE);
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfs.cacheDescriptor[index].locked = false;
    }
    entry->state = AFATFS_CACHE_STATE_DIRTY;
    entry->discardable = true;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE);
    afatfs.cacheDescriptor[1].discardable = true;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_READ);

    file->operation.state.appendFreeCluster.searchCluster = 32770;
    expectPhase(file, AFATFS_WRITE_PHASE_FIND_BITMAP_CHAIN);
    afatfs.journal.blockAllocation = true;
    expectPhase(file, AFATFS_WRITE_PHASE_ALLOC_FIND);
    afatfs.journal.blockAllocation = false;
    afatfs.allocationOwner = &afatfs.openFiles[1];
    expectPhase(file, AFATFS_WRITE_PHASE_ALLOC_FIND);
    afatfs.allocationOwner = NULL;
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_FAT32;
    expectPhase(file, AFATFS_WRITE_PHASE_ALLOC_FIND);

    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_EXFAT;
    file->operation.state.appendFreeCluster.searchCluster = 2;
    afatfs_findTraceBegin();
    entry->sectorIndex = afatfs_fileClusterToPhysical(20, 0);
    entry->state = AFATFS_CACHE_STATE_IN_SYNC;
    afatfs_findTraceBitmap(entry->sectorIndex);
    assert(afatfs_findTraceGet()->bitmapHits == 1);
    afatfs_findTraceReplace(0, 1234);
    assert(afatfs_findTraceGet()->bitmapEvictions == 1);
    afatfs_findTraceCapture(true);
    assert(afatfs_findTraceGet()->previousEvictedSector == entry->sectorIndex);
    assert(afatfs_findTraceGet()->previousReplacementSector == 1234);
    assert(afatfs_findTraceGet()->previousEvictionDetail.victimIndex == 0);
    assert(afatfs_findTraceGet()->previousEvictionDetail.cache[0].sector == entry->sectorIndex);
    uint32_t savedAccess = afatfs_findTraceGet()->previousEvictionDetail.cache[0].accessTimestamp;
    entry->accessTimestamp++;
    assert(afatfs_findTraceGet()->previousEvictionDetail.cache[0].accessTimestamp == savedAccess);
    afatfs.lastClusterAllocated = 77;
    afatfs_findTraceScanStart(100);
    for (unsigned cluster = 100; cluster < 1149; cluster++) {
        afatfs_findTraceScanCheck(cluster, true);
    }
    afatfs_findTraceScanCheck(1149, false);
    assert(afatfs_findTraceGet()->searchStartCluster == 100 && afatfs_findTraceGet()->searchHint == 77);
    assert(afatfs_findTraceGet()->searchChecks == 1050 && afatfs_findTraceGet()->rangeCount == 2);
    assert(afatfs_findTraceGet()->searchOccupiedChecks == 1049 && afatfs_findTraceGet()->searchFreeChecks == 1);
    assert(afatfs_findTraceGet()->searchFirstCheckedCluster == 100);
    assert(afatfs_findTraceGet()->searchLastCheckedCluster == 1149);
    assert(afatfs_findTraceGet()->searchMinCluster == 100 && afatfs_findTraceGet()->searchMaxCluster == 1149);
    assert(afatfs_findTraceGet()->ranges[0].firstCluster == 100);
    assert(afatfs_findTraceGet()->ranges[0].lastCluster == 1148);
    assert(afatfs_findTraceGet()->ranges[0].checks == 1049 && afatfs_findTraceGet()->ranges[0].allocated);
    assert(afatfs_findTraceGet()->ranges[1].firstCluster == 1149 && !afatfs_findTraceGet()->ranges[1].allocated);
    for (unsigned index = 0; index < AFATFS_FIND_TRACE_RANGE_CAPACITY; index++) {
        afatfs_findTraceScanCheck(2000 + index * 2, index % 2 != 0);
    }
    assert(afatfs_findTraceGet()->rangeCount == AFATFS_FIND_TRACE_RANGE_CAPACITY);
    assert(afatfs_findTraceGet()->droppedRangeChecks == 2);
    entry->state = AFATFS_CACHE_STATE_EMPTY;
    afatfs_findTraceBitmap(entry->sectorIndex);
    entry->state = AFATFS_CACHE_STATE_READING;
    afatfs_findTraceBitmap(entry->sectorIndex);
    assert(afatfs_findTraceGet()->bitmapMisses == 1);
    assert(afatfs_findTraceGet()->bitmapPending == 1);
    afatfs_findTraceWrite(0, false);
    assert(afatfs_findTraceGet()->findWrites == 1);
    assert(afatfs_findTraceGet()->eventCount == 3);
    afatfs_findTraceWrite(0, false);
    assert(afatfs_findTraceGet()->eventCount == 3 && afatfs_findTraceGet()->events[2].count == 2);
    for (unsigned index = 0; index < AFATFS_FIND_TRACE_EVENT_CAPACITY; index++) {
        entry->sectorIndex++;
        afatfs_findTraceWrite(0, false);
    }
    assert(afatfs_findTraceGet()->eventCount == AFATFS_FIND_TRACE_EVENT_CAPACITY);
    assert(afatfs_findTraceGet()->droppedEvents == 3);
    afatfs_findTraceCapture(false);
    afatfs_findTraceWrite(0, false);
    assert(afatfs_findTraceGet()->droppedEvents == 3);
    afatfs_findTraceBegin();
    assert(!afatfs_findTraceGet()->eventCount && !afatfs_findTraceGet()->bitmapHits);

    unsigned referenceReads = 0;
    unsigned referenceWrites = 0;
    for (unsigned enabled = 0; enabled < 4; enabled++) {
        memset(&afatfsFindStudy, 0, sizeof(afatfsFindStudy));
        format(false);
        unsigned initialReads = reads;
        unsigned initialWrites = writes;
        mount();
        afatfsFilePtr_t stream = openFile("TRACE.BIN", enabled < 2 ? "w" : "w+");
        assert(stream);
        if (enabled % 2) {
            afatfs_findTraceBegin();
            afatfs_findTraceCapture(true);
        }
        uint8_t payload[2048];
        memset(payload, 0x63, sizeof(payload));
        writeBytes(stream, payload, sizeof(payload));
        if (enabled >= 2) {
            // Read before fsync/close, then merge a partial update and reread.
            // Dirty/in-flight ownership must still protect the latest bytes.
            completed = false;
            assert(afatfs_fseek(stream, 0, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
            waitDone();
            readBytes(stream, payload, sizeof(payload));
            for (unsigned index = 0; index < sizeof(payload); index++) {
                assert(payload[index] == 0x63);
            }
            completed = false;
            assert(afatfs_fseek(stream, SECTOR + 3, AFATFS_SEEK_SET, fileDone, &callbackContext) !=
                AFATFS_OPERATION_FAILURE);
            waitDone();
            uint8_t patch[17];
            memset(patch, 0xA6, sizeof(patch));
            writeBytes(stream, patch, sizeof(patch));
            completed = false;
            assert(afatfs_fseek(stream, 0, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
            waitDone();
            readBytes(stream, payload, sizeof(payload));
            for (unsigned index = 0; index < sizeof(payload); index++) {
                assert(payload[index] == (index >= SECTOR + 3 && index < SECTOR + 3 + sizeof(patch) ? 0xA6 : 0x63));
            }
        }
        closeFile(stream);
        unmount();
        if (enabled % 2) {
            afatfs_findTraceCapture(false);
            assert(afatfs_findTraceGet()->bitmapHits);
            assert(afatfs_findTraceGet()->eventCount);
            assert(afatfs_findTraceGet()->searchChecks && afatfs_findTraceGet()->rangeCount);
            assert(afatfs_findTraceGet()->searchRead == (enabled >= 2));
            assert(afatfs_findTraceGet()->searchWrite);
            unsigned rangeChecks = 0;
            for (unsigned index = 0; index < afatfs_findTraceGet()->rangeCount; index++) {
                rangeChecks += afatfs_findTraceGet()->ranges[index].checks;
            }
            assert(rangeChecks == afatfs_findTraceGet()->searchChecks);
            assert(reads - initialReads == referenceReads && writes - initialWrites == referenceWrites);
        } else {
            referenceReads = reads - initialReads;
            referenceWrites = writes - initialWrites;
        }
    }
    return 0;
}
