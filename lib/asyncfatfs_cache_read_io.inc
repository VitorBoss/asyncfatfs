// Existing cache pages are the DMA destinations. Never read outside the
// filesystem-verified contiguous extent or overwrite a retained/dirty page.
static bool afatfs_cacheIoReadSectors(int cacheIndex, uint32_t blockIndex)
{
    uint8_t *buffers[AFATFS_CACHE_READ_WINDOW];
    uint32_t count = 1;
    buffers[0] = afatfs_cacheSectorGetMemory(cacheIndex);
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
    uint16_t limit = afatfs_readExtent(blockIndex, afatfs_readLimit(blockIndex));
    while (count < limit && count < AFATFS_CACHE_READ_WINDOW &&
        cacheIndex + count < AFATFS_NUM_CACHE_SECTORS) {
        int nextIndex = cacheIndex + (int)count;
        const afatfsCacheBlockDescriptor_t *next = &afatfs.cacheDescriptor[nextIndex];
        if (next->locked || next->retainCount ||
            (next->state != AFATFS_CACHE_STATE_EMPTY &&
                !(next->state == AFATFS_CACHE_STATE_IN_SYNC &&
                    (next->discardable || (next->sectorIndex >= afatfs.clusterStartSector && !afatfs_cacheIoBitmapPage(next)))))) {
            break;
        }
        bool duplicate = false;
        for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
            if (index != nextIndex && afatfs.cacheDescriptor[index].sectorIndex == blockIndex + count) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            break;
        }
        buffers[count] = afatfs_cacheSectorGetMemory(nextIndex);
        count++;
    }
#endif
    sdcardOperationStatus_e status = sdcard_readBlocks(blockIndex, buffers, count,
        afatfs_sdcardReadComplete, afatfs_mediaGeneration);
    if (status != SDCARD_OPERATION_IN_PROGRESS) {
        if (status != SDCARD_OPERATION_BUSY) {
            afatfs.lastError = AFATFS_ERROR_BACKEND_IO;
        }
        return false;
    }
    for (uint32_t offset = 1; offset < count; offset++) {
#ifdef AFATFS_DEBUG
        afatfs_findTraceReplace(cacheIndex + offset, blockIndex + offset);
#endif
        afatfs_cacheSectorInit(&afatfs.cacheDescriptor[cacheIndex + offset], blockIndex + offset, false);
        afatfs_cacheSetState(&afatfs.cacheDescriptor[cacheIndex + offset], AFATFS_CACHE_STATE_READING);
    }
    return true; // Caller marks the first page READING before any poll/callback.
}
