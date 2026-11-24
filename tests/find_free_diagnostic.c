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
    return 0;
}
