// Exercise AsyncFatFS vector cache placement, ownership and metadata barriers.
#include <cassert>
#include <cstdint>
#include <cstdio>
extern "C" {
#include "sdcard.h"
}
#define AFATFS_CACHE_IO_WINDOW 8
#define ASYNCFS_ENABLE_EXFAT
#define AFATFS_MIN_MULTIPLE_BLOCK_WRITE_COUNT 2
#define AFATFS_NUM_CACHE_SECTORS 8
#define AFATFS_CACHE_READ 1
#define AFATFS_CACHE_WRITE 2
#define AFATFS_CACHE_METADATA 32
#define AFATFS_CACHE_PAYLOAD 64
#define AFATFS_CACHE_CONTROL_WRITE 0
enum { AFATFS_CACHE_STATE_EMPTY, AFATFS_CACHE_STATE_IN_SYNC, AFATFS_CACHE_STATE_DIRTY,
    AFATFS_CACHE_STATE_WRITING, AFATFS_CACHE_STATE_READING };
enum { FAT_FILESYSTEM_TYPE_FAT32, FAT_FILESYSTEM_TYPE_EXFAT };
enum { AFATFS_ERROR_BACKEND_IO = 5 };
struct afatfsCacheBlockDescriptor_t {
    uint32_t sectorIndex;
    uint32_t writeTimestamp;
    unsigned consecutiveEraseBlockCount;
    unsigned state;
    bool locked;
    unsigned retainCount;
    bool discardable;
};
static struct {
    afatfsCacheBlockDescriptor_t cacheDescriptor[8];
    unsigned fileSystemType;
    uint32_t numClusters;
    uint32_t clusterStartSector;
    uint32_t sectorsPerCluster;
    uint32_t bitmapCluster;
    uint32_t bitmapCursorCluster;
    int cacheDirtyEntries;
    bool cacheFlushInProgress;
    int lastError;
} afatfs;
alignas(32) static uint8_t cache[8][512];
static uint32_t afatfs_mediaGeneration = 123;
static uint8_t *afatfs_cacheSectorGetMemory(int index) { return cache[index]; }
static void afatfs_sdcardWriteComplete(sdcardBlockOperation_e, uint32_t, uint8_t *, uint32_t) {}
static sdcardOperationStatus_e backendStatus = SDCARD_OPERATION_IN_PROGRESS;
static unsigned submittedCount;
extern "C" sdcardOperationStatus_e sdcard_writeBlocks(uint32_t sector, uint8_t *const buffers[], uint32_t count,
    sdcard_operationCompleteCallback_c callback, uint32_t token)
{
    assert(sector == 100 && token == afatfs_mediaGeneration && callback == afatfs_sdcardWriteComplete);
    assert(buffers[0] == cache[0] && buffers[1] == cache[1]);
    submittedCount = count;
    return backendStatus;
}
#include "../lib/asyncfatfs_cache_write_io.inc"

#define AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT 2
static uint16_t afatfs_readLimit(uint32_t blockIndex)
{
    assert(blockIndex == 100);
    return 4;
}

static uint16_t afatfs_readExtent(uint32_t blockIndex, uint16_t remaining)
{
    assert(blockIndex == 100);
    return remaining;
}

static void afatfs_cacheSectorInit(afatfsCacheBlockDescriptor_t *descriptor, uint32_t sectorIndex, bool locked)
{
    *descriptor = {};
    descriptor->sectorIndex = sectorIndex;
    descriptor->locked = locked;
}

static void afatfs_sdcardReadComplete(sdcardBlockOperation_e, uint32_t, uint8_t *, uint32_t)
{
}

extern "C" sdcardOperationStatus_e sdcard_readBlocks(uint32_t sectorIndex, uint8_t *const buffers[], uint32_t count,
    sdcard_operationCompleteCallback_c callback, uint32_t token)
{
    assert(sectorIndex == 100 && token == afatfs_mediaGeneration && callback == afatfs_sdcardReadComplete);
    for (unsigned index = 0; index < count; index++) {
        assert(buffers[index] == cache[index]);
    }
    submittedCount = count;
    return backendStatus;
}

#include "../lib/asyncfatfs_cache_read_io.inc"

static void clean()
{
    afatfs = {};
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_EXFAT;
    afatfs.numClusters = 1000;
    afatfs.clusterStartSector = 50;
    afatfs.sectorsPerCluster = 8;
    for (unsigned index = 0; index < 8; index++) {
        afatfs.cacheDescriptor[index].sectorIndex = 1000 + index;
        afatfs.cacheDescriptor[index].state = AFATFS_CACHE_STATE_IN_SYNC;
        afatfs.cacheDescriptor[index].discardable = true;
    }
    backendStatus = SDCARD_OPERATION_IN_PROGRESS;
    submittedCount = 0;
}
int main()
{
    clean();
    afatfs.cacheDescriptor[0].state = AFATFS_CACHE_STATE_EMPTY;
    afatfs.cacheDescriptor[0].sectorIndex = 100;
    assert(afatfs_cacheIoReadSectors(0, 100));
    assert(submittedCount == 4);
    assert(afatfs.cacheDescriptor[0].state == AFATFS_CACHE_STATE_EMPTY);
    for (unsigned index = 1; index < 4; index++) {
        assert(afatfs.cacheDescriptor[index].state == AFATFS_CACHE_STATE_READING);
        assert(afatfs.cacheDescriptor[index].sectorIndex == 100 + index);
    }
    clean();
    afatfs.bitmapCluster = 2;
    afatfs.cacheDescriptor[1].sectorIndex = 50;
    afatfs.cacheDescriptor[1].discardable = false;
    assert(afatfs_cacheIoReadSectors(0, 100));
    assert(submittedCount == 1);
    assert(afatfs.cacheDescriptor[1].sectorIndex == 50);
    clean();
    backendStatus = SDCARD_OPERATION_BUSY;
    assert(!afatfs_cacheIoReadSectors(0, 100));
    assert(afatfs.cacheDescriptor[1].state == AFATFS_CACHE_STATE_IN_SYNC);
    assert(afatfs.cacheDescriptor[1].sectorIndex == 1001);
    backendStatus = SDCARD_OPERATION_FAILURE;
    assert(!afatfs_cacheIoReadSectors(0, 100));
    assert(afatfs.lastError == AFATFS_ERROR_BACKEND_IO);
    afatfs.lastError = 0;
    backendStatus = SDCARD_OPERATION_SUCCESS;
    assert(!afatfs_cacheIoReadSectors(0, 100));
    assert(afatfs.lastError == AFATFS_ERROR_BACKEND_IO);

    const uint8_t payload = AFATFS_CACHE_WRITE | AFATFS_CACHE_PAYLOAD;
    clean();
    assert(afatfs_cacheIoPayloadVictim(100, payload) == 0);
    afatfs.cacheDescriptor[2] = {99, 10, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    assert(afatfs_cacheIoPayloadVictim(100, payload) == 3);
    afatfs.cacheDescriptor[3].locked = true;
    assert(afatfs_cacheIoPayloadVictim(100, payload) == 0);
    afatfs.cacheDescriptor[0].retainCount = 1;
    assert(afatfs_cacheIoPayloadVictim(100, payload) == 1);
    afatfs.cacheDescriptor[1].state = AFATFS_CACHE_STATE_WRITING;
    assert(afatfs_cacheIoPayloadVictim(100, payload) == 4);
    afatfs.cacheDescriptor[4].sectorIndex = 100;
    assert(afatfs_cacheIoPayloadVictim(100, payload) == -1);
    clean();
    assert(afatfs_cacheIoPayloadVictim(100, AFATFS_CACHE_READ) == -1);
    assert(afatfs_cacheIoPayloadVictim(100, payload | AFATFS_CACHE_METADATA) == -1);
    assert(afatfs_cacheIoPayloadVictim(9000, payload) == -1);
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_FAT32;
    assert(afatfs_cacheIoPayloadVictim(100, payload) == -1);
    clean();
    for (unsigned index = 0; index < 8; index++) {
        afatfs.cacheDescriptor[index].state = AFATFS_CACHE_STATE_DIRTY;
    }
    assert(afatfs_cacheIoPayloadVictim(100, payload) == -1);

    clean();
    int duplicate;
    const uint8_t overwrite = payload | AFATFS_CACHE_FULL_OVERWRITE;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == 2 && duplicate == -1);
    afatfs.cacheDescriptor[0].sectorIndex = 100;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == 2 && duplicate == 0);
    assert(afatfs.cacheDescriptor[0].sectorIndex == 100); // Selection itself never mutates data/identity.
    assert(afatfs_cacheIoPayloadSlot(100, payload, &duplicate) == -1); // Partial/RMW writes keep the cached image.
    afatfs.cacheDescriptor[0].state = AFATFS_CACHE_STATE_DIRTY;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == -1);
    afatfs.cacheDescriptor[0].state = AFATFS_CACHE_STATE_WRITING;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == -1);
    clean();
    afatfs.cacheDescriptor[2].state = AFATFS_CACHE_STATE_DIRTY; // Even metadata must be drained in order.
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == AFATFS_CACHE_IO_RETRY);
    afatfs.cacheDescriptor[2].state = AFATFS_CACHE_STATE_WRITING;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == AFATFS_CACHE_IO_RETRY);
    afatfs.cacheDescriptor[2].retainCount = 1;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == 0); // Retained ownership requires a progress fallback.
    afatfs.cacheDescriptor[2].retainCount = 0;
    afatfs.cacheDescriptor[2].locked = true;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == 0);
    assert(afatfs_cacheIoPayloadSlot(100, overwrite | AFATFS_CACHE_METADATA, &duplicate) == -1);
    afatfs.fileSystemType = FAT_FILESYSTEM_TYPE_FAT32;
    assert(afatfs_cacheIoPayloadSlot(100, overwrite, &duplicate) == -1);

    clean();
    for (unsigned offset = 0; offset < 8; offset++) {
        uint32_t sector = afatfs.clusterStartSector + 80 + offset;
        assert(afatfs_cacheIoPayloadSlot(sector, overwrite, &duplicate) == (int)offset && duplicate == -1);
        afatfs.cacheDescriptor[offset] = {sector, 10 + offset, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    }
    assert(afatfs_cacheIoPayloadSlot(afatfs.clusterStartSector + 88, overwrite, &duplicate) == AFATFS_CACHE_IO_RETRY);

    // Seven dirty payload pages must consume the clean bitmap slot to form eight.
    clean();
    for (unsigned index = 0; index < 7; index++) {
        afatfs.cacheDescriptor[index] = {100 + index, 10 + index, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    }
    afatfs.cacheDescriptor[7].discardable = false;
    afatfs.cacheDescriptor[7].sectorIndex = 50;
    assert(afatfs_cacheIoPayloadVictim(107, payload) == 7);
    assert(afatfs_cacheIoPayloadSlot(113, overwrite, &duplicate) == 7);
    afatfs.cacheDescriptor[7] = {107, 17, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    afatfs.cacheDirtyEntries = 8;
    assert(afatfs_cacheIoFlushSectors(0));
    assert(submittedCount == 8 && afatfs.cacheDirtyEntries == 0);
    for (unsigned index = 0; index < 8; index++) {
        assert(afatfs.cacheDescriptor[index].state == AFATFS_CACHE_STATE_WRITING);
    }
    assert(afatfs_cacheIoPayloadVictim(108, payload) == -1);
    assert(afatfs_cacheIoPayloadSlot(114, overwrite, &duplicate) == AFATFS_CACHE_IO_RETRY);

    clean();
    assert(!afatfs_cacheIoDeferPayloadFlush());
    afatfs.cacheDescriptor[0] = {100, 10, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    assert(afatfs_cacheIoDeferPayloadFlush());
    assert(!afatfs_cacheIoDeferPayloadFlush()); // A short write is not stranded without fsync.
    afatfs.cacheDescriptor[1] = {101, 20, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    assert(afatfs_cacheIoDeferPayloadFlush());
    afatfs.cacheDescriptor[2] = {102, 30, 0, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    assert(!afatfs_cacheIoDeferPayloadFlush()); // Metadata bypasses gathering immediately.
    for (unsigned index = 0; index < 8; index++) {
        afatfs.cacheDescriptor[index] = {100 + index, 10 + index, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    }
    assert(!afatfs_cacheIoDeferPayloadFlush()); // A full batch is ready now.

    clean();
    afatfs.cacheDescriptor[0] = {100, 10, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    afatfs.cacheDescriptor[1] = {101, 20, 1, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    afatfs.cacheDescriptor[2] = {102, 30, 0, AFATFS_CACHE_STATE_DIRTY, false, 0, true};
    afatfs.cacheDirtyEntries = 3;
    assert(afatfs_cacheIoFlushSectors(0));
    assert(submittedCount == 2 && afatfs.cacheDirtyEntries == 1 && afatfs.cacheFlushInProgress);
    assert(afatfs.cacheDescriptor[2].state == AFATFS_CACHE_STATE_DIRTY); // Metadata stays separate.
    afatfs.cacheDescriptor[0].state = AFATFS_CACHE_STATE_DIRTY;
    afatfs.cacheDescriptor[1].state = AFATFS_CACHE_STATE_DIRTY;
    afatfs.cacheDescriptor[1].consecutiveEraseBlockCount = 0; // Metadata barrier between payload pages.
    assert(!afatfs_cacheIoFlushSectors(0));
    afatfs.cacheDescriptor[1].consecutiveEraseBlockCount = 1;
    backendStatus = SDCARD_OPERATION_BUSY;
    assert(afatfs_cacheIoFlushSectors(0) && afatfs.cacheDescriptor[0].state == AFATFS_CACHE_STATE_DIRTY);
    backendStatus = SDCARD_OPERATION_FAILURE;
    assert(afatfs_cacheIoFlushSectors(0) && afatfs.lastError == AFATFS_ERROR_BACKEND_IO);
    afatfs.lastError = 0;
    backendStatus = SDCARD_OPERATION_SUCCESS;
    assert(afatfs_cacheIoFlushSectors(0) && afatfs.lastError == AFATFS_ERROR_BACKEND_IO);
    puts("PASS: exFAT victim eligibility, cache ownership, metadata barriers and batch submission");
}

