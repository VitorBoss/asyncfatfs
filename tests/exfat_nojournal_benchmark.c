// Exercise the A/B switch on clean exFAT, not a mock of the journal helpers.
#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main

int main(void)
{
    format(false);
    mount();
    assert(!afatfs_isReadOnly());
    assert(media[PARTITION * SECTOR + 106] & 2);
    afatfsFilePtr_t journalFile = openFile("AFATFS.JNL", "r");
#ifndef AFATFS_ENABLE_JOURNAL
    assert(!journalFile);
#else
    assert(journalFile);
    closeFile(journalFile);
#endif
    uint8_t payload[4096];
    for (unsigned index = 0; index < sizeof(payload); index++) {
        payload[index] = (uint8_t)(index * 7);
    }
    afatfsFilePtr_t file = openFile("BENCH.DAT", "w");
    assert(file);
    writeBytes(file, payload, sizeof(payload));
    closeFile(file);
    unmount();
    mount();
    file = openFile("BENCH.DAT", "r");
    assert(file);
    memset(payload, 0, sizeof(payload));
    readBytes(file, payload, sizeof(payload));
    for (unsigned index = 0; index < sizeof(payload); index++) {
        assert(payload[index] == (uint8_t)(index * 7));
    }
    closeFile(file);
    unmount();
    printf("Clean exFAT A/B workload: reads=%u writes=%u; data, dirty/clean markers and remount passed.\n", reads, writes);
#ifndef AFATFS_ENABLE_JOURNAL
    media[PARTITION * SECTOR + 106] |= 2;
    unsigned before = submittedWrites;
    mount();
    assert(afatfs_isReadOnly() && afatfs_getLastError() == AFATFS_ERROR_RECOVERY_REQUIRED);
    for (unsigned retry = 0; !afatfs_destroy(false); retry++) {
        assert(retry < 200000);
    }
    assert(submittedWrites == before && (media[PARTITION * SECTOR + 106] & 2));
    puts("No-journal test: no journal provisioned; dirty volume stayed read-only with zero writes.");
#endif
    // The same single option must control FAT32, including builds without LFN.
    exerciseFat(true, 1);
    mount();
    journalFile = openFile("AFATFS.JNL", "r");
#ifdef AFATFS_ENABLE_JOURNAL
    assert(journalFile);
    closeFile(journalFile);
#else
    assert(!journalFile);
#endif
    unmount();
    puts("Unified journal option: FAT32 follows the same enabled/disabled setting as exFAT.");
    return 0;
}
