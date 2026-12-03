#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main

// Repack the existing exFAT fixture into 4-KiB clusters, still within its 40-MiB
// medium. Eight payload sectors exercise cache eviction at cluster boundaries.
static void formatLargeClusters(void)
{
    format(false);
    for (unsigned number = CLUSTERS + 1; number >= 2; number--) {
        uint8_t *destination = media + (PARTITION + HEAP_OFFSET + (number - 2) * 8) * SECTOR;
        memmove(destination, cluster(number), SECTOR);
        memset(destination + SECTOR, 0, 7 * SECTOR);
    }
    uint8_t *bitmap = media + (PARTITION + HEAP_OFFSET + (20 - 2) * 8) * SECTOR;
    memcpy(bitmap + SECTOR, media + (PARTITION + HEAP_OFFSET + (300 - 2) * 8) * SECTOR, SECTOR);
    memcpy(bitmap + 2 * SECTOR, media + (PARTITION + HEAP_OFFSET + (21 - 2) * 8) * SECTOR, SECTOR);
    bitmap[(300 - 2) / 8] &= (uint8_t)~(1U << ((300 - 2) & 7));
    bitmap[(21 - 2) / 8] &= (uint8_t)~(1U << ((21 - 2) & 7));
    fat(20, 0xFFFFFFFF);
    fat(300, 0);
    fat(21, 0);
    // Remove the original fixture's sample file and its old allocation.
    bitmap[(1100 - 2) / 8] &= (uint8_t)~(1U << ((1100 - 2) & 7));
    bitmap[(1101 - 2) / 8] &= (uint8_t)~(1U << ((1101 - 2) & 7));
    fat(1100, 0);
    fat(1101, 0);
    uint8_t *directory = media + (PARTITION + HEAP_OFFSET + (5 - 2) * 8) * SECTOR;
    memset(directory + 2 * FAT_DIRECTORY_ENTRY_SIZE, 0, 8 * SECTOR - 2 * FAT_DIRECTORY_ENTRY_SIZE);
    uint8_t *root = media + (PARTITION + HEAP_OFFSET) * SECTOR;
    for (unsigned entry = 0; entry < 8 * SECTOR; entry += FAT_DIRECTORY_ENTRY_SIZE) {
        root[entry] = 0xA0;
    }
    mbrPartitionEntry_t *partition = (mbrPartitionEntry_t *)(media + 446);
    partition->numSectors = HEAP_OFFSET + CLUSTERS * 8;
    fatVolumeID_t *volume = (fatVolumeID_t *)(media + PARTITION * SECTOR);
    volume->exFat.volumeLength = partition->numSectors;
    volume->exFat.sectorsPerClusterShift = 3;
    bootChecksum();
    memcpy((uint8_t *)volume + 12 * SECTOR, volume, 12 * SECTOR);
}

int main(int argumentCount, char **arguments)
{
    if (argumentCount > 1) {
        ioDelay = (unsigned)strtoul(arguments[1], NULL, 10);
        assert(ioDelay > 0 && ioDelay <= 100);
    }
    formatLargeClusters();
    mount();
#ifdef AFATFS_CURSOR_BENCH_UPDATE_MODE
    afatfsFilePtr_t file = openFile("BENCH.DAT", "w+");
#else
    afatfsFilePtr_t file = openFile("BENCH.DAT", "w");
#endif
    assert(file);
    uint8_t payload[2048];
    memset(payload, 0x59, sizeof(payload));
    unsigned targetPolls = 0;
    unsigned targetCursorPolls = 0;
    unsigned targetPhases[AFATFS_WRITE_PHASE_COUNT] = {0};
    unsigned targetReads = 0;
    unsigned targetWrites = 0;
    unsigned totalPolls = 0;
    unsigned maximumPolls = 0;
    unsigned windowPolls = 0;
    for (unsigned request = 0; request < 4 * 1024 * 1024 / sizeof(payload); request++) {
        unsigned accepted = 0;
        unsigned requestPolls = 0;
        unsigned previousReads = reads;
        unsigned previousWrites = writes;
        for (unsigned polls = 0; accepted < sizeof(payload); polls++) {
            assert(polls < 200000);
            accepted += afatfs_fwrite(file, payload + accepted, sizeof(payload) - accepted);
            if (accepted < sizeof(payload)) {
                requestPolls++;
                totalPolls++;
                if (request == 3 * 1024 * 1024 / sizeof(payload)) {
                    targetPolls++;
                    targetCursorPolls += afatfs_writeDiagnosticPhase(file) == AFATFS_WRITE_PHASE_FAT_CURSOR;
                    targetPhases[afatfs_writeDiagnosticPhase(file)]++;
                }
                pump();
            }
        }
        if (requestPolls > maximumPolls) {
            maximumPolls = requestPolls;
        }
        if (request >= 3 * 1024 * 1024 / sizeof(payload) - 2 &&
            request <= 3 * 1024 * 1024 / sizeof(payload) + 2) {
            windowPolls += requestPolls;
        }
        if (request == 3 * 1024 * 1024 / sizeof(payload)) {
            targetReads = reads - previousReads;
            targetWrites = writes - previousWrites;
        }
    }
    uint32_t size;
    for (unsigned retry = 0; !afatfs_fGetSize(file, &size); retry++) {
        assert(retry < 200000);
        pump();
    }
    assert(size == 4 * 1024 * 1024);
    completed = false;
    assert(afatfs_fsync(file, fileDone, &callbackContext));
    unsigned syncPolls = 0;
    while (!completed) {
        assert(syncPolls < 200000);
        syncPolls++;
        pump();
    }
    closeFile(file);
    unmount();
    printf("WRITE_IO,%u,%u,TARGET_POLLS,%u,CURSOR_POLLS,%u\n", reads, writes, targetPolls, targetCursorPolls);
    printf("TARGET_IO,%u,%u\n", targetReads, targetWrites);
    printf("TOTAL_POLLS,%u,MAX_POLLS,%u,WINDOW_POLLS,%u\n", totalPolls, maximumPolls, windowPolls);
    printf("SYNC_POLLS,%u,WRITE_AND_SYNC_POLLS,%u\n", syncPolls, totalPolls + syncPolls);
    for (unsigned phase = 0; phase < AFATFS_WRITE_PHASE_COUNT; phase++) {
        if (targetPhases[phase]) {
            printf("TARGET_PHASE,%u,%u\n", phase, targetPhases[phase]);
        }
    }
    mount();
    file = openFile("BENCH.DAT", "r");
    assert(file);
    for (unsigned request = 0; request < 4 * 1024 * 1024 / sizeof(payload); request++) {
        memset(payload, 0, sizeof(payload));
        readBytes(file, payload, sizeof(payload));
        for (unsigned index = 0; index < sizeof(payload); index++) {
            assert(payload[index] == 0x59);
        }
    }
    for (unsigned retry = 0; !afatfs_fGetSize(file, &size); retry++) {
        assert(retry < 200000);
        pump();
    }
    closeFile(file);
    unmount();
    puts("exFAT 4-MiB append/readback and clean remount passed.");
    return 0;
}
