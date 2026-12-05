// Exercise allocation before submission, during DMA and after acknowledgement.
#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main
#include "../lib/asyncfatfs.c"

static void prepareCache(void)
{
    memset(&afatfs, 0, sizeof(afatfs));
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_EXFAT;
    afatfs.clusterStartSector = 100;
    afatfs.numClusters = 9000;
    afatfs.sectorsPerCluster = 1;
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        entry->sectorIndex = 100 + index;
        entry->state = AFATFS_CACHE_STATE_DIRTY;
        entry->discardable = true;
    }
    afatfs.cacheDescriptor[0].state = AFATFS_CACHE_STATE_IN_SYNC;
    afatfs.cacheDescriptor[0].discardable = false;
}

int main(void)
{
    prepareCache();
    // Clean metadata must not force a seven-sector flush or wait for an ACK.
    assert(afatfs_allocateCacheSector(200, NULL) == 0);
    assert(afatfs.cacheDescriptor[0].sectorIndex == 200);
    prepareCache();
    for (unsigned index = 1; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfs.cacheDescriptor[index].state = AFATFS_CACHE_STATE_WRITING;
    }
    afatfs.cacheFlushInProgress = true;
    assert(afatfs_allocateCacheSector(100, NULL) == 0);
    assert(afatfs_allocateCacheSector(200, NULL) == 0);
    for (unsigned index = 1; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        assert(afatfs.cacheDescriptor[index].state == AFATFS_CACHE_STATE_WRITING);
    }
    prepareCache();
    afatfs.cacheDescriptor[0].retainCount = 1;
    assert(afatfs_allocateCacheSector(200, NULL) == -1);
    afatfs.cacheDescriptor[0].retainCount = 0;
    afatfs.cacheDescriptor[0].locked = true;
    assert(afatfs_allocateCacheSector(200, NULL) == -1);

    // No releasable data: small caches must still be able to evict metadata.
    prepareCache();
    for (unsigned index = 1; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfs.cacheDescriptor[index].retainCount = 1;
    }
    assert(afatfs_allocateCacheSector(200, NULL) == 0);
    prepareCache();
    for (unsigned index = 1; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfs.cacheDescriptor[index].locked = true;
    }
    assert(afatfs_allocateCacheSector(200, NULL) == 0);
    prepareCache();
    afatfs.cacheDescriptor[1].state = AFATFS_CACHE_STATE_EMPTY;
    assert(afatfs_allocateCacheSector(200, NULL) == 1);
    prepareCache();
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_FAT32;
    assert(afatfs_allocateCacheSector(200, NULL) == 0);
    puts("exFAT throughput policy: clean metadata reuse, owned-page safety and cache hits passed.");
    return 0;
}
