#include <assert.h>
#include "../examples/sd_benchmark/sdcard_impl.h"
#include "../lib/asyncfatfs.c"

static void flushCachePage(afatfsCacheBlockDescriptor_t *entry)
{
    for (unsigned retry = 0; entry->state != AFATFS_CACHE_STATE_IN_SYNC; retry++) {
        assert(retry < 200000 && sdcard_isFunctional());
        if (entry->state == AFATFS_CACHE_STATE_DIRTY) {
            afatfs_cacheFlushSector((int)(entry - afatfs.cacheDescriptor));
        }
        sdcard_poll();
    }
}

bool benchmarkMetadataBoundary(bool failStop)
{
    afatfs_resetMediaSession(AFATFS_FILESYSTEM_STATE_READY);
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_FAT32;
    afatfs.fatStartSector = 10;
    afatfs.fatSectors = 8;
    afatfs.clusterStartSector = 100;
    afatfs.sectorsPerCluster = 1;
    afatfs.numClusters = 924;
    uint8_t *buffer;
    assert(afatfs_cacheSector(100, &buffer, AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD, 0) == AFATFS_OPERATION_SUCCESS);
    memset(buffer, 0x51, FAT_SUPPORTED_SECTOR_SIZE);
    assert(afatfs_cacheSector(101, &buffer, AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD, 0) == AFATFS_OPERATION_SUCCESS);
    memset(buffer, 0x52, FAT_SUPPORTED_SECTOR_SIZE);
    afatfsCacheBlockDescriptor_t *entry = afatfs_findCacheSector(100);
    assert(entry);
    flushCachePage(entry);
    entry = afatfs_findCacheSector(101);
    assert(entry && entry->consecutiveEraseBlockCount == AFATFS_CACHE_PAYLOAD_NO_ERASE_HINT);
    flushCachePage(entry);
    assert(sdcard.multiWrite && !sdcard.multiWriteBlocksRemain);
    // Physical adjacency alone must not merge directory/FAT/bitmap metadata
    // into the live data stream, even when no disk read forces a stop.
    assert(afatfs_cacheSector(102, &buffer, AFATFS_CACHE_WRITE | AFATFS_CACHE_METADATA, 0) == AFATFS_OPERATION_SUCCESS);
    memset(buffer, 0xE2, FAT_SUPPORTED_SECTOR_SIZE);
    entry = afatfs_findCacheSector(102);
    assert(entry && entry->consecutiveEraseBlockCount == AFATFS_CACHE_CONTROL_WRITE);
    afatfs_cacheFlushSector((int)(entry - afatfs.cacheDescriptor));
    assert(entry->state == AFATFS_CACHE_STATE_DIRTY && sdcard.state == SDCARD_STATE_STOP_WRITE_TOKEN);
    for (unsigned retry = 0; sdcard.state != SDCARD_STATE_READY && sdcard.state != SDCARD_STATE_NOT_PRESENT; retry++) {
        assert(retry < 200000);
        sdcard_poll();
    }
    afatfs_cacheFlushSector((int)(entry - afatfs.cacheDescriptor));
    if (failStop) {
        assert(sdcard.state == SDCARD_STATE_NOT_PRESENT && entry->state == AFATFS_CACHE_STATE_DIRTY);
        assert(afatfs.lastError == AFATFS_ERROR_BACKEND_IO && !afatfs.cacheFlushInProgress);
        return false;
    }
    flushCachePage(entry);
    assert(entry->state == AFATFS_CACHE_STATE_IN_SYNC && !sdcard.multiWrite);
    return true;
}
