#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main
#include "../lib/asyncfatfs.c"

int main(void)
{
    format(false);
    mount();
    afatfsFile_t *file = openFile("CURSOR.BIN", "w+");
    assert(file && file->exfatAllocationExact);
    uint8_t payload[SECTOR];
    memset(payload, 0x6D, sizeof(payload));
    writeBytes(file, payload, sizeof(payload));
    afatfs_fileRewind(file);
    while (!afatfs_flush()) {
        pump();
    }
    uint32_t first = file->firstCluster;
    uint32_t fatSector = afatfs.fatStartSector + first / AFATFS_FAT32_FAT_ENTRIES_PER_SECTOR;
    for (unsigned index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        afatfsCacheBlockDescriptor_t *entry = &afatfs.cacheDescriptor[index];
        if (entry->sectorIndex == fatSector) {
            assert(!entry->locked && !entry->retainCount && entry->state == AFATFS_CACHE_STATE_IN_SYNC);
            entry->state = AFATFS_CACHE_STATE_EMPTY;
        }
    }
    unsigned before = reads;
    assert(afatfs_fseekInternal(file, SECTOR, NULL, NULL) == AFATFS_OPERATION_SUCCESS);
    assert(reads == before && !io.pending && file->operation.active == AFATFS_FILE_OPERATION_NONE);
    assert(file->cursorOffset == SECTOR && file->cursorPreviousCluster == first);
    assert(afatfs_isEndOfAllocatedFile(file));
    writeBytes(file, payload, sizeof(payload));
    uint32_t tail = file->cursorPreviousCluster;
    closeFile(file);
    unmount();

    // Existing chains can have allocated clusters beyond the rounded DataLength.
    // Never infer EOC from physicalSize for such a reopened FAT-linked stream.
    assert(!isOccupied(1102));
    fat(tail, 1102);
    fat(1102, 0xFFFFFFFF);
    occupied(1102);
    mount();
    file = openFile("CURSOR.BIN", "r+");
    assert(file && !file->exfatNoFatChain && !file->exfatAllocationExact);
    completed = false;
    assert(afatfs_fseek(file, 2 * SECTOR, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    assert(file->cursorCluster == 1102 && !afatfs_isEndOfAllocatedFile(file));
    closeFile(file);
    unmount();
    puts("exFAT cursor: owned EOC needs no cache/FAT read; reopened hidden tail is traversed normally.");
    return 0;
}
