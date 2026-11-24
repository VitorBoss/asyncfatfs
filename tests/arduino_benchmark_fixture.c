// Exercise the actual sketch against the delayed backend and cache ownership checks.
#define main unusedFilesystemSuiteMain
#define sdcard_poll fixturePoll
#include "test_exfat.c"
#undef sdcard_poll
#undef main

static bool initialized;
static bool corruptReads;
static bool stalled;
static uint32_t dataStart;

bool benchmarkFixtureBegin(void)
{
    if (!initialized) {
        memset(media, 0, sizeof(media));
        const uint32_t clusterCount = 65530;
        const uint32_t fatSectors = ((clusterCount + 2) * 4 + SECTOR - 1) / SECTOR;
        mbrPartitionEntry_t *partition = (mbrPartitionEntry_t *)(media + 446);
        partition->type = MBR_PARTITION_TYPE_FAT32;
        partition->lbaBegin = PARTITION;
        partition->numSectors = 1 + 2 * fatSectors + clusterCount;
        media[510] = 0x55;
        media[511] = 0xAA;
        fatVolumeID_t *volume = (fatVolumeID_t *)(media + PARTITION * SECTOR);
        volume->jmpBoot[0] = 0xEB;
        volume->jmpBoot[1] = 0x3C;
        volume->jmpBoot[2] = 0x90;
        volume->fat.bytesPerSector = SECTOR;
        volume->fat.sectorsPerCluster = 1;
        volume->fat.reservedSectorCount = 1;
        volume->fat.numFATs = 2;
        volume->fat.totalSectors32 = partition->numSectors;
        volume->fat.fatDescriptor.fat32.FATSize32 = fatSectors;
        volume->fat.fatDescriptor.fat32.rootCluster = 2;
        media[PARTITION * SECTOR + 510] = 0x55;
        media[PARTITION * SECTOR + 511] = 0xAA;
        for (unsigned index = 0; index < 2; index++) {
            uint8_t *table = media + (PARTITION + 1 + index * fatSectors) * SECTOR;
            put32(table, 0x0FFFFFF8);
            put32(table + 4, 0x0FFFFFFF);
            put32(table + 8, 0x0FFFFFFF);
        }
        dataStart = PARTITION + 1 + 2 * fatSectors;
        initialized = true;
    }
    memset(&io, 0, sizeof(io));
    cardPresent = true;
    holdIO = stalled;
    reads = 0;
    writes = 0;
    return true;
}

bool sdcard_poll(void)
{
    bool reading = io.pending && !io.write;
    bool ready = fixturePoll();
    if (reading && !io.pending && corruptReads && io.block > dataStart) {
        // Damage an interior byte: the original last-byte-only check misses it.
        io.buffer[200] ^= 0x5A;
        corruptReads = false;
    }
    return ready;
}

void benchmarkFixtureEnd(void)
{
    assert(afatfs_canPowerOff() && !io.pending);
    fatVolumeID_t *volume = (fatVolumeID_t *)(media + PARTITION * SECTOR);
    uint32_t fatBytes = volume->fat.fatDescriptor.fat32.FATSize32 * SECTOR;
    assert(!memcmp(media + (PARTITION + 1) * SECTOR, media + (PARTITION + 1) * SECTOR + fatBytes, fatBytes));
}

void benchmarkFixtureFailure(bool corrupt, bool stall)
{
    afatfs_destroy(true);
    corruptReads = corrupt;
    stalled = stall;
}

uint32_t benchmarkFixtureReads(void)
{
    return reads;
}

uint32_t benchmarkFixtureWrites(void)
{
    return writes;
}
