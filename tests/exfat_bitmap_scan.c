#define main unusedFilesystemRegressionMain
#include "test_exfat.c"
#undef main
#include "../lib/asyncfatfs.c"

static void expectScan(afatfsClusterSearchCondition_e condition, uint32_t first, uint32_t limit)
{
    uint32_t expected = first;
    while (expected < limit && isOccupied(expected) != (condition == CLUSTER_SEARCH_OCCUPIED)) {
        expected++;
    }
    uint32_t candidate = first;
    afatfsFindClusterStatus_e status;
    unsigned retries = 0;
    do {
        uint32_t previous = candidate;
        status = afatfs_findClusterWithCondition(condition, &candidate, limit);
        assert(candidate >= previous && candidate - previous <= AFATFS_EXFAT_CLUSTER_SCAN_POLL_BUDGET);
        assert(++retries < 200000);
        if (status == AFATFS_FIND_CLUSTER_IN_PROGRESS) {
            pump();
        }
    } while (status == AFATFS_FIND_CLUSTER_IN_PROGRESS);
    assert(candidate == expected);
    assert(status == (expected == limit ? AFATFS_FIND_CLUSTER_NOT_FOUND : AFATFS_FIND_CLUSTER_FOUND));
}

int main(void)
{
    format(false);
    for (unsigned number = 40; number <= 1088; number++) {
        occupied(number);
    }
    // Cross the page boundary into the fragmented bitmap's second cluster.
    for (unsigned number = 4095; number <= 4360; number++) {
        occupied(number);
    }
    mount();
    static const uint32_t starts[] = {2, 3, 7, 8, 9, 39, 40, 255, 256, 257, 4095, 4097, 4098, 4100, 8999, 9001};
    for (unsigned index = 0; index < sizeof(starts) / sizeof(starts[0]); index++) {
        expectScan(CLUSTER_SEARCH_FREE, starts[index], CLUSTERS + FAT_SMALLEST_LEGAL_CLUSTER_NUMBER);
        expectScan(CLUSTER_SEARCH_OCCUPIED, starts[index], CLUSTERS + FAT_SMALLEST_LEGAL_CLUSTER_NUMBER);
    }
    expectScan(CLUSTER_SEARCH_FREE, 40, 40);
    expectScan(CLUSTER_SEARCH_FREE, 40, 48);
    expectScan(CLUSTER_SEARCH_FREE, 40, 296);
    expectScan(CLUSTER_SEARCH_FREE, 40, 1089);
    expectScan(CLUSTER_SEARCH_FREE, 40, 1090);
    uint32_t invalid = 1;
    assert(afatfs_findClusterWithCondition(CLUSTER_SEARCH_FREE, &invalid, 2) == AFATFS_FIND_CLUSTER_FATAL);
    invalid = CLUSTERS + FAT_SMALLEST_LEGAL_CLUSTER_NUMBER;
    assert(afatfs_findClusterWithCondition(CLUSTER_SEARCH_FREE, &invalid, invalid + 1) == AFATFS_FIND_CLUSTER_FATAL);
    // Truncated bitmap must fail before accessing bytes outside its declared length.
    uint32_t savedLength = afatfs.bitmapLength;
    afatfs.bitmapLength = 1;
    invalid = 10;
    assert(afatfs_findClusterWithCondition(CLUSTER_SEARCH_FREE, &invalid, 11) == AFATFS_FIND_CLUSTER_FATAL);
    afatfs.bitmapLength = savedLength;
    bool allocated;
    while (afatfs_exfatBitmap(40, false, false, &allocated) == AFATFS_OPERATION_IN_PROGRESS) {
        pump();
    }
    afatfsFile_t *observer = &afatfs.openFiles[0];
    assert(observer->type == AFATFS_FILE_TYPE_NONE);
    observer->type = AFATFS_FILE_TYPE_NORMAL;
    observer->operation.active = AFATFS_FILE_OPERATION_APPEND_FREE_CLUSTER;
    observer->operation.state.appendFreeCluster.phase = AFATFS_APPEND_FREE_CLUSTER_PHASE_FIND_FREESPACE;
    afatfs_findTraceBegin();
    afatfs_findTraceCapture(true);
    uint32_t candidate = 40;
    unsigned calls = 0;
    unsigned previousReads = reads;
    unsigned previousWrites = writes;
    afatfsFindClusterStatus_e result;
    do {
        uint32_t previous = candidate;
        result = afatfs_findClusterWithCondition(CLUSTER_SEARCH_FREE, &candidate, CLUSTERS + 2);
        assert(candidate - previous <= AFATFS_EXFAT_CLUSTER_SCAN_POLL_BUDGET);
        assert(++calls < 200000);
    } while (result == AFATFS_FIND_CLUSTER_IN_PROGRESS);
    assert(result == AFATFS_FIND_CLUSTER_FOUND);
    assert(reads == previousReads && writes == previousWrites);
    assert(afatfs_findTraceGet()->bitmapHits == calls);
    assert(afatfs_findTraceGet()->searchChecks == candidate - 40 + 1);
#ifndef AFATFS_ENABLE_JOURNAL
    assert(candidate == 1089 && afatfs_findTraceGet()->searchChecks == 1050 && calls == 5);
#endif
    afatfs_findTraceCapture(false);
    memset(observer, 0, sizeof(*observer));
    unmount();
    puts("Bitmap scan: scalar oracle, free/occupied, unaligned/page/fragment boundaries, limits and 256-candidate budget passed.");
    return 0;
}
