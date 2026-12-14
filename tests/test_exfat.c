// Synthetic exFAT media and delayed block I/O; no external disk images are required.
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asyncfatfs.h"
#include "sdcard.h"

#define SECTOR 512U
#define CLUSTERS 9000U
#define PARTITION 1U
#define FAT_OFFSET 24U
#define HEAP_OFFSET 96U
#define VOLUME_SECTORS (HEAP_OFFSET + CLUSTERS)
static uint8_t media[40U * 1024 * 1024];
static struct {
    bool pending : 1;
    bool write : 1;
    unsigned delay;
    uint32_t block;
    uint8_t *buffer;
    uint8_t writeSnapshot[SECTOR];
    sdcard_operationCompleteCallback_c callback;
    uint32_t user;
} io;
static unsigned ioDelay = 2;
static unsigned reads;
static unsigned writes;
static uint32_t countFirst;
static uint32_t countEnd;
static unsigned countedWrites;
static unsigned submittedWrites;
static bool holdIO;
static bool cardPresent = true;
typedef enum {
    FAIL_NONE,
    FAIL_READ_CALLBACK,
    FAIL_WRITE_CALLBACK,
    FAIL_READ_SUBMIT,
    FAIL_WRITE_SUBMIT,
    FAIL_END_WRITE,
    FAIL_READ_CORRUPT
} backendFailure_e;
typedef enum {
    TARGET_DATA,
    TARGET_BOOT,
    TARGET_JOURNAL_READ,
    TARGET_UNDO,
    TARGET_RECORD,
    TARGET_PUBLISH,
    TARGET_COMMIT,
    TARGET_RELEASE,
    TARGET_STOP,
    TARGET_PREFETCH
} backendFailureTarget_e;
static struct {
    backendFailure_e kind;
    backendFailureTarget_e target;
    uint32_t journalSector;
    uint32_t journalSectors;
    uint32_t sector;
    unsigned hits;
} backendFailure;
static unsigned failedWriteCompletions;
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
static struct {
    uint32_t next;
    uint32_t remaining;
    unsigned sessions;
    unsigned blocks;
    unsigned beginFailures;
    unsigned stopFailures;
    unsigned stopBusy;
    bool active;
} readBatch;
#endif

static bool injectBackendFailure(backendFailure_e kind, uint32_t block, const uint8_t *bytes)
{
    if (backendFailure.kind != kind) {
        return false;
    }
    bool journal =
        block >= backendFailure.journalSector && block - backendFailure.journalSector < backendFailure.journalSectors;
    bool match = false;
    switch (backendFailure.target) {
        case TARGET_DATA:
            match = !journal && bytes && bytes[0] == 0xD3;
            break;
        case TARGET_BOOT:
            match = block == PARTITION;
            break;
        case TARGET_JOURNAL_READ:
            match = journal;
            break;
        case TARGET_UNDO:
            match = journal && bytes && memcmp(bytes, "AFJNL002", 8) && memcmp(bytes, "AFUNDO02", 8) &&
                memcmp(bytes, "AFJFT001", 8) && memcmp(bytes, "AFFUNDO1", 8);
            break;
        case TARGET_RECORD:
            match = journal && bytes && (!memcmp(bytes, "AFUNDO02", 8) || !memcmp(bytes, "AFFUNDO1", 8));
            break;
        case TARGET_PUBLISH:
        case TARGET_COMMIT:
        case TARGET_RELEASE:
            if (journal && bytes && (!memcmp(bytes, "AFJNL002", 8) || !memcmp(bytes, "AFJFT001", 8))) {
                uint32_t active = bytes[20];
                uint32_t owned = bytes[24];
                match = backendFailure.target == TARGET_PUBLISH ? active && (bytes[16] || bytes[17])
                    : backendFailure.target == TARGET_COMMIT    ? !active && owned
                                                                : !active && !owned;
            }
            break;
        case TARGET_STOP:
            match = true;
            break;
        case TARGET_PREFETCH:
            match = block == backendFailure.sector;
            break;
    }
    if (match) {
        backendFailure.hits++;
    }
    return match;
}
static unsigned endWriteBusy;
#define TRACE_CAPACITY 256
typedef struct {
    uint32_t sector;
    uint8_t bytes[SECTOR];
} durableWrite_t;
static durableWrite_t *captureWrites;
static unsigned captureCount;

static uint8_t *cluster(uint32_t count)
{
    return media + (PARTITION + HEAP_OFFSET + count - 2) * SECTOR;
}
static void put32(uint8_t *buffer, uint32_t count)
{
    for (unsigned i = 0; i < 4; i++) {
        buffer[i] = (uint8_t)(count >> (8 * i));
    }
}
static uint32_t get32(const uint8_t *buffer)
{
    return buffer[0] | (uint32_t)buffer[1] << 8 | (uint32_t)buffer[2] << 16 | (uint32_t)buffer[3] << 24;
}
static void fat(uint32_t count, uint32_t next)
{
    put32(media + (PARTITION + FAT_OFFSET) * SECTOR + count * 4, next);
}
static uint32_t bitmapClusters[] = {20, 300, 21};
static void occupied(uint32_t count)
{
    unsigned bit = count - 2;
    cluster(bitmapClusters[bit / (SECTOR * 8)])[bit / 8 % SECTOR] |= 1U << (bit & 7);
}
static bool isOccupied(uint32_t count)
{
    unsigned bit = count - 2;
    return (cluster(bitmapClusters[bit / (SECTOR * 8)])[bit / 8 % SECTOR] & (1U << (bit & 7))) != 0;
}
static uint16_t checksum(const uint8_t *buffer, unsigned size)
{
    uint16_t sum = 0;
    for (unsigned n = 0; n < size; n++) {
        if (n == 2 || n == 3) {
            continue;
        }
        sum = (uint16_t)((sum & 1 ? 0x8000 : 0) + (sum >> 1) + buffer[n]);
    }
    return sum;
}
static uint16_t nameHash(const char *text)
{
    uint16_t hash = 0;
    for (; *text; text++) {
        unsigned ch = (unsigned char)*text;
        if (ch >= 'a' && ch <= 'z') {
            ch -= 32;
        }
        hash = (uint16_t)((hash & 1 ? 0x8000 : 0) + (hash >> 1) + ch);
        hash = (uint16_t)((hash & 1 ? 0x8000 : 0) + (hash >> 1));
    }
    return hash;
}
static uint32_t tableChecksum(const uint8_t *buffer, unsigned size)
{
    uint32_t sum = 0;
    for (unsigned n = 0; n < size; n++) {
        sum = (sum >> 1 | sum << 31) + buffer[n];
    }
    return sum;
}
static void bootChecksum(void)
{
    uint8_t *boot = media + PARTITION * SECTOR;
    uint32_t sum = 0;
    for (unsigned n = 0; n < 11 * SECTOR; n++) {
        if (n != 106 && n != 107 && n != 112) {
            sum = (sum >> 1 | sum << 31) + boot[n];
        }
    }
    for (unsigned n = 0; n < SECTOR; n += 4) {
        put32(boot + 11 * SECTOR + n, sum);
    }
}
static void format(bool fullTable)
{
    memset(media, 0, sizeof(media));
    memset(&io, 0, sizeof(io));
    reads = writes = 0;
    submittedWrites = 0;
    holdIO = false;
    cardPresent = true;
    memset(&backendFailure, 0, sizeof(backendFailure));
    failedWriteCompletions = 0;
    mbrPartitionEntry_t *part = (mbrPartitionEntry_t *)(media + 446);
    part->type = MBR_PARTITION_TYPE_EXFAT;
    part->lbaBegin = PARTITION;
    part->numSectors = VOLUME_SECTORS;
    media[510] = 0x55;
    media[511] = 0xAA;
    uint8_t *boot = media + PARTITION * SECTOR;
    fatVolumeID_t *volume = (fatVolumeID_t *)boot;
    volume->jmpBoot[0] = 0xEB;
    volume->jmpBoot[1] = 0x76;
    volume->jmpBoot[2] = 0x90;
    memcpy(volume->oemName, "EXFAT   ", 8);
    volume->exFat.partitionOffset = PARTITION;
    volume->exFat.volumeLength = VOLUME_SECTORS;
    volume->exFat.fatOffset = FAT_OFFSET;
    volume->exFat.fatLength = 71;
    volume->exFat.clusterHeapOffset = HEAP_OFFSET;
    volume->exFat.clusterCount = CLUSTERS;
    volume->exFat.rootDirectoryCluster = 2;
    volume->exFat.fileSystemRevision = 0x100;
    volume->exFat.bytesPerSectorShift = 9;
    volume->exFat.numFATs = 1;
    boot[510] = 0x55;
    boot[511] = 0xAA;
    for (unsigned n = 1; n <= 8; n++) {
        put32(boot + n * SECTOR + 508, 0xAA550000);
    }
    fat(0, 0xFFFFFFF8);
    fat(1, 0xFFFFFFFF);
    fat(2, 5);
    fat(5, 0xFFFFFFFF);
    occupied(2);
    occupied(5);
    for (unsigned n = 0; n < 3; n++) {
        occupied(bitmapClusters[n]);
        fat(bitmapClusters[n], n == 2 ? 0xFFFFFFFF : bitmapClusters[n + 1]);
    }
    // Force mount to follow the root FAT chain to find the mandatory metadata.
    for (unsigned n = 0; n < 16; n++) {
        cluster(2)[n * 32] = 0xA0;
    }
    exFatUpTableEntry_t *map = (exFatUpTableEntry_t *)cluster(5);
    map->type = EXFAT_DIR_BITMAP;
    map->firstCluster = bitmapClusters[0];
    map->dataSize = (CLUSTERS + 7) / 8;
    static uint8_t table[131072];
    unsigned tableSize;
    if (fullTable) {
        tableSize = sizeof(table);
        for (unsigned n = 0; n < 65536; n++) {
            uint16_t upper = n >= 'a' && n <= 'z' ? n - 32 : n;
            table[2 * n] = (uint8_t)upper;
            table[2 * n + 1] = (uint8_t)(upper >> 8);
        }
    } else {
        tableSize = 262;
        for (unsigned n = 0; n < 128; n++) {
            table[2 * n] = n >= 'a' && n <= 'z' ? n - 32 : n;
            table[2 * n + 1] = 0;
        }
        table[256] = 0xFF;
        table[257] = 0xFF; // Identity skip, followed by U+FFFF.
        table[258] = 0x7F;
        table[259] = 0xFF;
        table[260] = 0xFF;
        table[261] = 0xFF;
    }
    exFatUpTableEntry_t *upcase = map + 1;
    upcase->type = EXFAT_DIR_UPCASE;
    upcase->firstCluster = 500;
    upcase->dataSize = tableSize;
    upcase->tableChecksum = tableChecksum(table, tableSize);
    for (unsigned n = 0; n < (tableSize + SECTOR - 1) / SECTOR; n++) {
        uint32_t cur = 500 + n * 2;
        unsigned count = tableSize - n * SECTOR;
        if (count > SECTOR) {
            count = SECTOR;
        }
        memcpy(cluster(cur), table + n * SECTOR, count);
        occupied(cur);
        fat(cur, (n + 1) * SECTOR < tableSize ? cur + 2 : 0xFFFFFFFF);
    }
    // Existing NoFatChain stream: its FAT entries are deliberately zero.
    uint8_t *set = cluster(5) + 64;
    exFatFileEntry_t *file = (exFatFileEntry_t *)set;
    exFatStreamEntry_t *stream = (exFatStreamEntry_t *)(set + 32);
    file->type = EXFAT_DIR_FILEDIR;
    file->numOfEntries = 2;
    file->fileAttirb = FAT_FILE_ATTRIBUTE_ARCHIVE;
    stream->type = EXFAT_DIR_STREAM;
    stream->flags = 3;
    stream->nameLength = 12;
    stream->nameHash = nameHash("existing.bin");
    stream->firstCluster = 1100;
    stream->fileSize = 500;
    stream->dataSize = 700;
    set[64] = EXFAT_DIR_FILENAME;
    for (unsigned n = 0; n < 12; n++) {
        set[66 + 2 * n] = (uint8_t)"existing.bin"[n];
    }
    file->checksum = checksum(set, 96);
    // Data after the first end marker is undefined and must not become visible on insertion.
    for (unsigned n = 6; n < 16; n++) {
        cluster(5)[n * 32] = EXFAT_DIR_FILENAME;
    }
    occupied(1100);
    occupied(1101);
    memset(cluster(1100), 0xAB, 2 * SECTOR);
    bootChecksum();
    memcpy(boot + 12 * SECTOR, boot, 12 * SECTOR);
}

static bool queueBackendIO(uint32_t block, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t user)
{
    if (!cardPresent || io.pending) {
        return false;
    }
    assert(block < sizeof(media) / SECTOR);
    io.pending = true;
    io.write = false;
    io.delay = ioDelay;
    io.block = block;
    io.buffer = buffer;
    io.callback = callback;
    io.user = user;
    return true;
}
bool sdcard_readBlock(uint32_t block, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t user)
{
    if (io.pending || injectBackendFailure(FAIL_READ_SUBMIT, block, NULL)) {
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
        if (!io.pending) {
            readBatch.active = false;
        }
#endif
        return false;
    }
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
    if (readBatch.active) {
        if (readBatch.next == block && readBatch.remaining) {
            readBatch.next++;
            readBatch.remaining--;
            readBatch.blocks++;
            readBatch.active = readBatch.remaining != 0;
        } else {
            readBatch.active = false;
        }
    }
#endif
    return queueBackendIO(block, buffer, callback, user);
}
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
bool sdcard_isReadBlockInSequence(uint32_t block)
{
    return cardPresent && !io.pending && !readBatch.stopBusy && !readBatch.stopFailures &&
        readBatch.active && readBatch.remaining && readBatch.next == block;
}

sdcardOperationStatus_e sdcard_beginReadBlocks(uint32_t block, uint32_t count)
{
    if (!cardPresent) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (io.pending) {
        return SDCARD_OPERATION_BUSY;
    }
    if (readBatch.beginFailures) {
        readBatch.beginFailures--;
        return SDCARD_OPERATION_FAILURE;
    }
    assert(count >= 2 && block < sizeof(media) / SECTOR && count <= sizeof(media) / SECTOR - block);
    if (readBatch.active && readBatch.next == block && readBatch.remaining) {
        return SDCARD_OPERATION_SUCCESS;
    }
    readBatch.next = block;
    readBatch.remaining = count;
    readBatch.active = true;
    readBatch.sessions++;
    return SDCARD_OPERATION_SUCCESS;
}

sdcardOperationStatus_e sdcard_endReadBlocks(void)
{
    if (!cardPresent || readBatch.stopFailures) {
        if (readBatch.stopFailures) {
            readBatch.stopFailures--;
        }
        return SDCARD_OPERATION_FAILURE;
    }
    if ((io.pending && !io.write) || readBatch.stopBusy) {
        if (readBatch.stopBusy) {
            readBatch.stopBusy--;
        }
        return SDCARD_OPERATION_BUSY;
    }
    readBatch.active = false;
    return SDCARD_OPERATION_SUCCESS;
}
#endif

sdcardOperationStatus_e sdcard_writeBlock(
    uint32_t block, uint8_t *buffer, sdcard_operationCompleteCallback_c callback, uint32_t user)
{
    if (!cardPresent) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (io.pending) {
        return SDCARD_OPERATION_BUSY;
    }
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
    readBatch.active = false;
#endif
    if (injectBackendFailure(FAIL_WRITE_SUBMIT, block, buffer)) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (!queueBackendIO(block, buffer, callback, user)) {
        return SDCARD_OPERATION_BUSY;
    }
    io.write = true;
    memcpy(io.writeSnapshot, buffer, SECTOR);
    submittedWrites++;
    return SDCARD_OPERATION_IN_PROGRESS;
}
bool sdcard_poll(void)
{
    if (!cardPresent) {
        return false;
    }
    if (io.pending && holdIO) {
        return false;
    }
    if (io.pending && --io.delay == 0) {
        bool failed = injectBackendFailure(
            io.write ? FAIL_WRITE_CALLBACK : FAIL_READ_CALLBACK, io.block, io.write ? io.writeSnapshot : NULL);
        if (failed && io.write) {
            // A failed ACK does not imply that the medium was left untouched.
            memcpy(media + io.block * SECTOR, io.writeSnapshot, SECTOR / 2);
            failedWriteCompletions++;
        } else if (failed) {
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
            readBatch.active = false;
#endif
            memset(io.buffer, 0xE7, SECTOR / 2); // Invalid partial read, never usable.
        }
        if (!failed && io.write) {
            memcpy(media + io.block * SECTOR, io.writeSnapshot, SECTOR);
            writes++;
            countedWrites += io.block >= countFirst && io.block < countEnd;
            if (captureWrites) {
                assert(captureCount < TRACE_CAPACITY);
                captureWrites[captureCount].sector = io.block;
                memcpy(captureWrites[captureCount++].bytes, io.writeSnapshot, SECTOR);
            }
        } else if (!failed) {
            memcpy(io.buffer, media + io.block * SECTOR, SECTOR);
            reads++;
            if (injectBackendFailure(FAIL_READ_CORRUPT, io.block, NULL)) {
                io.buffer[200] ^= 0x5A;
            }
        }
        sdcard_operationCompleteCallback_c callback = io.callback;
        io.pending = false;
        if (callback) {
            callback(io.write ? SDCARD_BLOCK_OPERATION_WRITE : SDCARD_BLOCK_OPERATION_READ, io.block,
                failed ? NULL : io.buffer, io.user);
        }
    }
    return !io.pending;
}
sdcardOperationStatus_e sdcard_beginWriteBlocks(uint32_t block, uint32_t count)
{
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
    if (io.pending) {
        return SDCARD_OPERATION_BUSY;
    }
    readBatch.active = false;
#endif
    (void)block;
    (void)count;
    return SDCARD_OPERATION_SUCCESS;
}
sdcardOperationStatus_e sdcard_endWriteBlocks(void)
{
    if (!cardPresent) {
        return SDCARD_OPERATION_FAILURE;
    }
    if (injectBackendFailure(FAIL_END_WRITE, 0, NULL)) {
        return SDCARD_OPERATION_FAILURE;
    }
    // Reserve this delay for the final shutdown barrier; close now also ends writes.
    if (endWriteBusy && afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_STOPPING) {
        endWriteBusy--;
        return SDCARD_OPERATION_BUSY;
    }
    return io.pending ? SDCARD_OPERATION_BUSY : SDCARD_OPERATION_SUCCESS;
}
void sdcard_setProfilerCallback(sdcard_profilerCallback_c callback)
{
    (void)callback;
}
void sdcard_reset(void)
{
#ifdef AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT
    readBatch.active = false;
    readBatch.remaining = 0;
#endif
    memset(&io, 0, sizeof(io));
}

static bool completed;
static afatfsFilePtr_t opened;
static int callbackContext;
static void fileDone(afatfsFilePtr_t file, void *user)
{
    assert(user == &callbackContext);
    opened = file;
    completed = true;
}
static void done(void *user)
{
    assert(user == &callbackContext);
    completed = true;
}
static void pump(void)
{
    afatfs_poll();
    assert(afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL);
    if (io.pending) {
        assert(!afatfs_isIdle());
    }
    assert(!afatfs_canPowerOff());
}
static void waitDone(void)
{
    for (unsigned n = 0; !completed; n++) {
        assert(n < 200000);
        pump();
    }
}
static void mount(void)
{
    afatfs_init();
    assert(!afatfs_isIdle() && !afatfs_canPowerOff());
    assert(!afatfs_destroy(false) && afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_INITIALIZATION);
    assert(afatfs_getFreeBufferSpace() == 0);
    assert(afatfs_getFileFreeBufferSpace(NULL) == 0);
    for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY; n++) {
        assert(n < 200000);
        pump();
    }
}
static afatfsFilePtr_t openFile(const char *name, const char *mode)
{
    completed = false;
    opened = NULL;
    assert(afatfs_fopen(name, mode, fileDone, &callbackContext));
    waitDone();
    return opened;
}
static void closeFile(afatfsFilePtr_t file)
{
    completed = false;
    assert(afatfs_fclose(file, done, &callbackContext));
    waitDone();
}
static void writeBytes(afatfsFilePtr_t file, const uint8_t *buffer, unsigned count)
{
    unsigned offset = 0;
    for (unsigned n = 0; offset < count; n++) {
        assert(n < 200000);
        offset += afatfs_fwrite(file, buffer + offset, count - offset);
        pump();
    }
    // The final sector can leave an append or seek operation pending.
    uint32_t size;
    for (unsigned n = 0; !afatfs_fGetSize(file, &size); n++) {
        assert(n < 200000);
        pump();
    }
}
static void readBytes(afatfsFilePtr_t file, uint8_t *buffer, unsigned count)
{
    unsigned offset = 0;
    for (unsigned n = 0; offset < count; n++) {
        assert(n < 200000);
        offset += afatfs_fread(file, buffer + offset, count - offset);
        pump();
    }
}

static void fileInfoWait(afatfsFilePtr_t file, afatfsDirEntry_t *entry)
{
    afatfsOperationStatus_e status;
    for (unsigned n = 0; (status = afatfs_fGetFileInfo(file, entry)) == AFATFS_OPERATION_IN_PROGRESS; n++) {
        assert(n < 200000);
        afatfs_poll();
    }
    assert(status == AFATFS_OPERATION_SUCCESS && entry->kind == AFATFS_DIR_ENTRY_FILE);
}

// Some allocation paths can commit data before writeBytes returns. Failure
// fixtures explicitly dirty a byte so they always have a real transfer to hold.
static void dirtyLastByte(afatfsFilePtr_t file, uint32_t offset, uint8_t value)
{
    assert(afatfs_fseek(file, (int32_t)offset, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    uint32_t position;
    for (unsigned retry = 0; !afatfs_ftell(file, &position); retry++) {
        assert(retry < 200000);
        pump();
    }
    assert(position == offset);
    for (unsigned retry = 0; afatfs_fwrite(file, &value, 1) != 1; retry++) {
        assert(retry < 200000);
        pump();
    }
}
static void unmount(void)
{
    for (unsigned n = 0; !afatfs_destroy(false); n++) {
        assert(n < 200000);
    }
    assert(!io.pending);
    assert(afatfs_isIdle() && afatfs_canPowerOff());
    assert(afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_STOPPED);
    assert(afatfs_destroy(false) && afatfs_canPowerOff()); // Idempotent clean shutdown.
    assert((media[PARTITION * SECTOR + 106] & 2) == 0);
    assert(afatfs_getFreeBufferSpace() == 0);
}
// A logger that checks the free buffer space before every small record. Between transfers most polls find no work;
// with AFATFS_POLL_SKIP_IDLE and AFATFS_DEBUG every skipped pass is run anyway and must change nothing.
static void exerciseSmallRecordLogger(void)
{
    static uint8_t check[16384];
    uint8_t record[32];
    afatfsFilePtr_t file = openFile("small.log", "w");
    assert(file);
    unsigned written = 0;
    for (unsigned n = 0; written < sizeof(check); n++) {
        assert(n < 2000000);
        if (afatfs_getFreeBufferSpace() >= sizeof(record)) {
            for (unsigned index = 0; index < sizeof(record); index++) {
                record[index] = (uint8_t)((written + index) * 7u + 3u);
            }
            written += afatfs_fwrite(file, record, sizeof(record));
        }
        pump();
    }
    assert(written == sizeof(check));
    closeFile(file);
    file = openFile("small.log", "r");
    assert(file);
    readBytes(file, check, sizeof(check));
    for (unsigned index = 0; index < sizeof(check); index++) {
        assert(check[index] == (uint8_t)(index * 7u + 3u));
    }
    closeFile(file);
    puts("small-record logger with free-space checks: passed");
}
static void exercise(bool fullTable)
{
    format(fullTable);
    mount();
    afatfsFilePtr_t file = openFile("EXISTING.BIN", "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    assert(stream.fileSize == 700 && stream.firstCluster == 1100);
    uint8_t data[2000];
    readBytes(file, data, 700);
    for (unsigned n = 0; n < 700; n++) {
        assert(data[n] == (n < 500 ? 0xAB : 0));
    }
    completed = false;
    assert(afatfs_fseek(file, 0, AFATFS_SEEK_END, fileDone, &callbackContext) == AFATFS_OPERATION_SUCCESS);
    assert(completed); // Even a seek to the current position must invoke the callback.
    completed = false;
    assert(afatfs_fseek(file, -5000, AFATFS_SEEK_CUR, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    uint32_t position;
    assert(afatfs_ftell(file, &position) && position == 0);
    closeFile(file);
    file = openFile("short.txt", "w");
    assert(file);
    closeFile(file);
    // Extend beyond the contiguous allocation and require conversion to a FAT chain.
    file = openFile("existing.bin", "a");
    assert(file);
    memset(data, 0x5A, sizeof(data));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    mount();
    file = openFile("Existing.bin", "r");
    assert(file);
    readBytes(file, data, 700);
    for (unsigned n = 0; n < 700; n++) {
        assert(data[n] == (n < 500 ? 0xAB : 0));
    }
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x5A);
    }
    closeFile(file);
    // A maximum-length ASCII name needs nineteen entries, crossing sectors and clusters.
    char longName[256];
    memset(longName, 'x', 255);
    longName[255] = 0;
    file = openFile(longName, "w");
    assert(file);
    for (unsigned n = 0; n < sizeof(data); n++) {
        data[n] = (uint8_t)n;
    }
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    mount();
    file = openFile(longName, "r");
    assert(file);
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == (uint8_t)n);
    }
    closeFile(file);
    file = openFile("existing.bin", "w");
    assert(file);
    closeFile(file);
    unmount();
    mount();
    file = openFile("existing.bin", "r");
    assert(file);
    uint32_t truncatedSize;
    assert(afatfs_fGetSize(file, &truncatedSize) && truncatedSize == 0);
    assert(afatfs_feof(file));
    closeFile(file);
    assert(!isOccupied(1100) && !isOccupied(1101));
    for (unsigned n = 0; n < 12; n++) {
        char name[32];
        sprintf(name, "file number %u.txt", n);
        file = openFile(name, "w");
        assert(file);
        closeFile(file);
    }
    file = openFile(longName, "r+");
    assert(file);
    completed = false;
    assert(afatfs_funlink(file, done, &callbackContext));
    waitDone();
    assert(!openFile(longName, "r"));
    assert(!openFile("bad/name", "w"));
    assert(!openFile("\xC3\xA1", "w")); // The public API remains ASCII.
    completed = false;
    assert(afatfs_mkdir("sub directory", fileDone, &callbackContext));
    waitDone();
    assert(opened);
    afatfsFilePtr_t dir = opened;
    assert(afatfs_chdir(dir));
    closeFile(dir);
    file = openFile("child.txt", "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"hello", 5);
    closeFile(file);
    assert(afatfs_chdir(NULL));
    unmount();
    mount();
    completed = false;
    assert(afatfs_mkdir("sub directory", fileDone, &callbackContext));
    waitDone();
    assert(opened);
    dir = opened;
    assert(afatfs_chdir(dir));
    closeFile(dir);
    file = openFile("CHILD.TXT", "r");
    assert(file);
    readBytes(file, data, 5);
    assert(memcmp(data, "hello", 5) == 0);
    closeFile(file);
    assert(afatfs_chdir(NULL));
    unmount();
    assert(!isOccupied(1100) && !isOccupied(1101));
    printf("exFAT %s up-case table: passed (%u reads, %u writes)\n", fullTable ? "fragmented" : "compressed", reads,
        writes);
}
static void rejectCorruption(unsigned offset, uint8_t value, bool fixChecksum)
{
    format(false);
    media[PARTITION * SECTOR + offset] = value;
    if (fixChecksum) {
        bootChecksum();
    }
    afatfs_init();
    for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL; n++) {
        assert(n < 10000);
        afatfs_poll();
    }
    assert(afatfs_getLastError() == AFATFS_ERROR_BAD_FILESYSTEM_HEADER);
    while (io.pending) {
        sdcard_poll();
    }
    assert(afatfs_destroy(true));
}
static void exerciseBitmapAndContiguousDelete(void)
{
    format(false);
    mount();
    afatfsFilePtr_t truncateFile = openFile("existing.bin", "r+");
    assert(truncateFile);
    completed = false;
    assert(afatfs_fseek(truncateFile, 0, AFATFS_SEEK_END, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    completed = false;
    assert(afatfs_ftruncate(truncateFile, fileDone, &callbackContext));
    waitDone();
    uint32_t eofSize;
    assert(afatfs_fGetSize(truncateFile, &eofSize) && eofSize == 700);
    assert(afatfs_fseek(truncateFile, 0, AFATFS_SEEK_SET, NULL, NULL) == AFATFS_OPERATION_SUCCESS);
    completed = false;
    assert(afatfs_ftruncate(truncateFile, fileDone, &callbackContext));
    waitDone();
    uint32_t size;
    assert(afatfs_fGetSize(truncateFile, &size) && size == 0);
    uint32_t position;
    assert(afatfs_ftell(truncateFile, &position) && position == 0);
    closeFile(truncateFile);
    unmount();
    mount();
    truncateFile = openFile("existing.bin", "r");
    assert(truncateFile);
    assert(afatfs_fGetSize(truncateFile, &size) && size == 0);
    closeFile(truncateFile);
    unmount();
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("existing.bin", "r+");
    assert(file);
    completed = false;
    assert(afatfs_funlink(file, done, &callbackContext));
    waitDone();
    unmount();
    assert(!isOccupied(1100) && !isOccupied(1101));
    // Force the allocator through two bitmap FAT links, with all lower clusters occupied.
    memset(cluster(bitmapClusters[0]), 0xFF, SECTOR);
    memset(cluster(bitmapClusters[1]), 0xFF, SECTOR);
    mount();
    file = openFile("upper bitmap.txt", "w");
    assert(file);
    uint8_t data[1024];
    memset(data, 0x6C, sizeof(data));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    assert(isOccupied(8194) && isOccupied(8195));
    // A contiguous regular file may stay NoFatChain, leaving its FAT entries unused.
    uint32_t upperLink = get32(media + (PARTITION + FAT_OFFSET) * SECTOR + 8194 * 4);
    assert(upperLink == 8195 || upperLink == 0);
    mount();
    file = openFile("upper bitmap.txt", "r");
    assert(file);
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x6C);
    }
    closeFile(file);
    file = openFile("upper bitmap.txt", "w");
    assert(file);
    closeFile(file);
    unmount();
    assert(!isOccupied(8194) && !isOccupied(8195));
    puts("exFAT fragmented bitmap and NoFatChain deletion: passed");
}
typedef struct {
    bool done;
    afatfsFilePtr_t file;
} pendingOpen_t;
static void concurrentOpen(afatfsFilePtr_t file, void *user)
{
    pendingOpen_t *pending = (pendingOpen_t *)user;
    pending->file = file;
    pending->done = true;
}

static void holdPowerOffTransfer(bool shuttingDown)
{
    assert(io.pending);
    holdIO = true;
    unsigned delay = io.delay;
    unsigned beforeReads = reads;
    unsigned beforeWrites = writes;
    unsigned beforeSubmitted = submittedWrites;
    for (unsigned n = 0; n < 8; n++) {
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(
            io.delay == delay && reads == beforeReads && writes == beforeWrites && submittedWrites == beforeSubmitted);
        if (shuttingDown) {
            assert(!afatfs_destroy(false));
        } else {
            afatfs_poll();
        }
        assert(io.pending && !afatfs_isIdle() && !afatfs_canPowerOff());
    }
    assert(io.delay == delay && reads == beforeReads && writes == beforeWrites && submittedWrites == beforeSubmitted);
    holdIO = false;
}

// Two writers, a third handle doing speculative reads, delayed storage ACKs,
// and shutdown while the writers still own partially filled data sectors.
static void exerciseConcurrentPowerOff(const char *readerName, uint32_t journalSector, uint32_t journalSectors)
{
    pendingOpen_t a = {0};
    pendingOpen_t b = {0};
    assert(afatfs_fopen("PWR-A.BIN", "w", concurrentOpen, &a));
    assert(afatfs_fopen("PWR-B.BIN", "w", concurrentOpen, &b));
    for (unsigned n = 0; !a.done || !b.done; n++) {
        assert(n < 200000 && !afatfs_isIdle() && !afatfs_canPowerOff());
        pump();
    }
    assert(a.file && b.file);
    afatfsFilePtr_t reader = openFile(readerName, "r");
    assert(reader);
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    assert(!io.pending && afatfs_isIdle() && !afatfs_canPowerOff());
    assert(afatfs_getLastError() == AFATFS_ERROR_NONE); // BUSY is not an I/O error.
    unsigned started = submittedWrites;
    unsigned completedBefore = writes;
    afatfs_fprefetch(reader);
    assert(io.pending && !io.write);
    // Queue both allocations behind the outstanding prefetch.
    uint8_t one[1700];
    uint8_t two[2300];
    memset(one, 0xD1, sizeof(one));
    memset(two, 0xE2, sizeof(two));
    unsigned x = afatfs_fwrite(a.file, one, sizeof(one));
    unsigned y = afatfs_fwrite(b.file, two, sizeof(two));
    holdPowerOffTransfer(false);
    bool heldJournal = false;
    for (unsigned n = 0; x < sizeof(one) || y < sizeof(two); n++) {
        assert(n < 200000 && !afatfs_canPowerOff());
        if (!heldJournal && io.pending && io.write && io.block >= journalSector &&
            io.block - journalSector < journalSectors) {
            holdPowerOffTransfer(false);
            heldJournal = true;
        }
        x += afatfs_fwrite(a.file, one + x, sizeof(one) - x);
        y += afatfs_fwrite(b.file, two + y, sizeof(two) - y);
        pump();
    }
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    assert(!io.pending && !afatfs_isIdle() && !afatfs_canPowerOff()); // Partial buffers remain dirty/locked.
    assert(!journalSectors || heldJournal);
    completed = false;
    assert(afatfs_fseek(reader, 512, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    afatfs_fprefetch(reader);
    assert(io.pending && !io.write);
    holdPowerOffTransfer(true); // Destruction must also wait for speculative I/O.
    endWriteBusy = 4;
    bool heldData = false;
    bool heldCommit = false;
    bool heldRelease = false;
    bool heldClean = false;
    bool sawBackendWait = false;
    for (unsigned n = 0;; n++) {
        assert(n < 200000 && !afatfs_canPowerOff());
        if (io.pending && io.write) {
            bool journal = io.block >= journalSector && io.block - journalSector < journalSectors;
            if (!heldData && !journal && (io.buffer[0] == 0xD1 || io.buffer[0] == 0xE2)) {
                holdPowerOffTransfer(true);
                heldData = true;
            } else if (journal && !memcmp(io.buffer, "AFJNL002", 8) && get32(io.buffer + 20) == 0) {
                if (!heldCommit && get32(io.buffer + 24) == 1) {
                    holdPowerOffTransfer(true);
                    heldCommit = true;
                } else if (!heldRelease && get32(io.buffer + 24) == 0) {
                    holdPowerOffTransfer(true);
                    heldRelease = true;
                }
            } else if (journalSectors && !heldClean && io.block == PARTITION && !(io.buffer[106] & 2)) {
                holdPowerOffTransfer(true);
                heldClean = true;
            }
        }
        bool stopped = afatfs_destroy(false);
        if (stopped) {
            assert(afatfs_canPowerOff() && afatfs_isIdle() && !io.pending && !endWriteBusy);
            assert(submittedWrites - started == writes - completedBefore);
            break;
        }
        assert(!afatfs_canPowerOff());
        if (afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_STOPPING) {
            assert(!afatfs_isIdle());
            sawBackendWait = true;
        }
    }
    assert(heldData && sawBackendWait);
    if (journalSectors) {
        assert(heldCommit && heldRelease && heldClean && !(media[PARTITION * SECTOR + 106] & 2));
    }
    // A positive answer must remain stable without submitting any later storage writes.
    unsigned finalWrites = writes;
    unsigned finalSubmitted = submittedWrites;
    for (unsigned n = 0; n < 16; n++) {
        afatfs_poll();
        assert(afatfs_canPowerOff() && afatfs_isIdle() && !io.pending);
        assert(writes == finalWrites && submittedWrites == finalSubmitted);
    }
    mount();
    assert(!afatfs_canPowerOff());
    afatfsFilePtr_t file = openFile("PWR-A.BIN", "r");
    assert(file);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size == sizeof(one));
    memset(one, 0, sizeof(one));
    readBytes(file, one, sizeof(one));
    for (unsigned n = 0; n < sizeof(one); n++) {
        assert(one[n] == 0xD1);
    }
    closeFile(file);
    file = openFile("PWR-B.BIN", "r");
    assert(file);
    assert(afatfs_fGetSize(file, &size) && size == sizeof(two));
    memset(two, 0, sizeof(two));
    readBytes(file, two, sizeof(two));
    for (unsigned n = 0; n < sizeof(two); n++) {
        assert(two[n] == 0xE2);
    }
    closeFile(file);
    unmount();
    printf("concurrent power-off (%s, delay %u): held I/O, final ACKs and remounted data passed\n",
        journalSectors ? "exFAT journal" : "FAT", ioDelay);
}

static void exerciseBackendFailure(
    backendFailure_e kind, backendFailureTarget_e target, uint32_t journalSector, uint32_t journalSectors)
{
    char name[256];
    if (journalSectors) {
        memset(name, 'e', 251);
        memcpy(name + 251, ".bin", 5);
    } else {
        strcpy(name, "IOFAIL.BIN");
    }
    afatfsFilePtr_t file = openFile(name, "w");
    assert(file);
    uint8_t data[2000];
    memset(data, 0xD3, sizeof(data));
    writeBytes(file, data, sizeof(data));
    afatfsFilePtr_t other = openFile("IOKEEP.BIN", "w");
    assert(other);
    uint8_t otherData[777];
    memset(otherData, 0xA6, sizeof(otherData));
    writeBytes(other, otherData, sizeof(otherData));
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    dirtyLastByte(file, sizeof(data) - 1, data[sizeof(data) - 1]);
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    assert(!io.pending && !afatfs_isIdle()); // The explicit dirty byte stays locked until shutdown.
    unsigned submitted = submittedWrites;
    unsigned durable = writes;
    unsigned failed = failedWriteCompletions;
    backendFailure.kind = kind;
    backendFailure.target = target;
    backendFailure.journalSector = journalSector;
    backendFailure.journalSectors = journalSectors;
    backendFailure.hits = 0;
    for (unsigned n = 0;; n++) {
        assert(n < 20000 && !afatfs_canPowerOff());
        bool stopped = afatfs_destroy(false);
        assert(!stopped && !afatfs_canPowerOff());
        if (backendFailure.hits) {
            assert(!afatfs_isIdle());
        }
        if (backendFailure.hits >= 3) {
            break;
        }
    }
    // Persistent failure must never grant shutdown, including between retry attempts.
    for (unsigned n = 0; n < 32; n++) {
        assert(!afatfs_destroy(false));
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        if (journalSectors && target == TARGET_BOOT && (kind == FAIL_WRITE_CALLBACK || kind == FAIL_WRITE_SUBMIT)) {
            const uint8_t *header = media + journalSector * SECTOR;
            if ((int32_t)(get32(header + SECTOR + 8) - get32(header + 8)) > 0) {
                header += SECTOR;
            }
            assert(get32(header + 24) == 1 && !get32(header + 20) && !get32(header + 16));
        }
    }
    if (kind != FAIL_READ_SUBMIT) {
        assert(afatfs_getLastError() == AFATFS_ERROR_BACKEND_IO);
    }
    unsigned hits = backendFailure.hits;
    backendFailure.kind = FAIL_NONE;
    for (unsigned n = 0; !afatfs_destroy(false); n++) {
        assert(n < 200000 && !afatfs_canPowerOff());
    }
    assert(afatfs_canPowerOff() && afatfs_isIdle() && !io.pending);
    assert(submittedWrites - submitted == writes - durable + failedWriteCompletions - failed);
    mount();
    file = openFile(name, "r");
    assert(file);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size == sizeof(data));
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0xD3);
    }
    closeFile(file);
    other = openFile("IOKEEP.BIN", "r");
    assert(other);
    assert(afatfs_fGetSize(other, &size) && size == sizeof(otherData));
    memset(otherData, 0, sizeof(otherData));
    readBytes(other, otherData, sizeof(otherData));
    for (unsigned n = 0; n < sizeof(otherData); n++) {
        assert(otherData[n] == 0xA6);
    }
    closeFile(other);
    unmount();
    printf("backend failure (%s, kind %u, target %u): %u failures blocked power-off; retry and remount passed\n",
        journalSectors ? "journaled" : "FAT", (unsigned)kind, (unsigned)target, hits);
}

static void exerciseFailedPrefetch(const char *source)
{
    afatfsFilePtr_t writer = openFile("RFAIL.BIN", "w");
    assert(writer);
    uint8_t data[1000];
    memset(data, 0x5C, sizeof(data));
    writeBytes(writer, data, sizeof(data));
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    afatfsFilePtr_t reader = openFile(source, "r");
    assert(reader);
    afatfs_fprefetch(reader);
    assert(io.pending && !io.write);
    uint8_t expected = media[io.block * SECTOR];
    backendFailure.kind = FAIL_READ_CALLBACK;
    backendFailure.target = TARGET_PREFETCH;
    backendFailure.sector = io.block;
    backendFailure.hits = 0;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        while (io.pending) {
            pump();
        }
        assert(backendFailure.hits == attempt + 1);
        assert(afatfs_getLastError() == AFATFS_ERROR_BACKEND_IO);
        uint32_t position;
        assert(afatfs_ftell(reader, &position) && position == 0);
        assert(afatfs_fread(reader, data, 1) == 0 && io.pending);
    }
    backendFailure.kind = FAIL_NONE;
    readBytes(reader, data, 1);
    assert(data[0] == expected);
    assert(!afatfs_canPowerOff());
    closeFile(reader);
    unmount();
    mount();
    reader = openFile("RFAIL.BIN", "r");
    assert(reader);
    uint32_t size;
    assert(afatfs_fGetSize(reader, &size) && size == sizeof(data));
    readBytes(reader, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x5C);
    }
    closeFile(reader);
    unmount();
    puts("failed prefetch with pending writer: retries preserved cursor and shutdown data");
}

#if AFATFS_JOURNAL_RAM_RECORDS == 0
static void exerciseRuntimeJournalCorruption(void)
{
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("AFATFS.JNL", "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    backendFailure.journalSector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
    backendFailure.journalSectors = (uint32_t)stream.fileSize / SECTOR;
    closeFile(file);
    char name[256];
    memset(name, 'c', 251);
    memcpy(name + 251, ".bin", 5);
    file = openFile(name, "w");
    assert(file);
    uint8_t data[2000];
    memset(data, 0x6A, sizeof(data));
    writeBytes(file, data, sizeof(data));
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    backendFailure.kind = FAIL_READ_CORRUPT;
    backendFailure.target = TARGET_JOURNAL_READ;
    backendFailure.hits = 0;
    for (unsigned n = 0; !afatfs_isReadOnly(); n++) {
        assert(n < 200000 && !afatfs_destroy(false) && !afatfs_canPowerOff());
    }
    assert(backendFailure.hits == 1 && afatfs_getLastError() == AFATFS_ERROR_RECOVERY_REQUIRED);
    assert(!io.pending);
    backendFailure.kind = FAIL_NONE;
    unsigned frozenWrites = writes;
    unsigned frozenSubmitted = submittedWrites;
    for (unsigned n = 0; n < 32; n++) {
        assert(!afatfs_destroy(false) && !afatfs_flush());
        afatfs_poll();
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(writes == frozenWrites && submittedWrites == frozenSubmitted && !io.pending);
    }
    // Explicit simulated forced discard is not a clean shutdown authorization.
    assert(afatfs_destroy(true) && !afatfs_canPowerOff());
    mount();
    assert(!afatfs_isReadOnly());
    file = openFile("existing.bin", "r");
    assert(file);
    readBytes(file, data, 700);
    for (unsigned n = 0; n < 700; n++) {
        assert(data[n] == (n < 500 ? 0xAB : 0));
    }
    closeFile(file);
    unmount();
    puts("runtime journal CRC error: preserved state, blocked clean shutdown, healthy-media replay passed");
}
#endif

static void exerciseJournalBackendFailures(void)
{
    static const struct {
        backendFailure_e kind;
        backendFailureTarget_e target;
    } cases[] = {// Start with ownership release: all file handles have already closed here.
        {FAIL_WRITE_CALLBACK, TARGET_RELEASE}, {FAIL_WRITE_SUBMIT, TARGET_RELEASE}, {FAIL_WRITE_CALLBACK, TARGET_DATA},
        {FAIL_WRITE_SUBMIT, TARGET_DATA}, {FAIL_READ_CALLBACK, TARGET_BOOT}, {FAIL_READ_SUBMIT, TARGET_BOOT},
        {FAIL_WRITE_CALLBACK, TARGET_BOOT}, {FAIL_WRITE_SUBMIT, TARGET_BOOT},
#if AFATFS_JOURNAL_RAM_RECORDS == 0
        // Only builds without the RAM copy of record targets read records back at runtime.
        {FAIL_READ_CALLBACK, TARGET_JOURNAL_READ}, {FAIL_READ_SUBMIT, TARGET_JOURNAL_READ},
#endif
        {FAIL_WRITE_CALLBACK, TARGET_UNDO}, {FAIL_WRITE_CALLBACK, TARGET_RECORD}, {FAIL_WRITE_CALLBACK, TARGET_PUBLISH},
        {FAIL_WRITE_CALLBACK, TARGET_COMMIT}, {FAIL_WRITE_SUBMIT, TARGET_COMMIT}, {FAIL_END_WRITE, TARGET_STOP}};
    for (unsigned n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
        format(false);
        mount();
        afatfsFilePtr_t file = openFile("AFATFS.JNL", "r");
        assert(file);
        afatfsDirEntry_t stream;
        fileInfoWait(file, &stream);
        uint32_t sector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
        uint32_t sectors = (uint32_t)stream.fileSize / SECTOR;
        closeFile(file);
        exerciseBackendFailure(cases[n].kind, cases[n].target, sector, sectors);
    }
    format(false);
    mount();
    exerciseFailedPrefetch("existing.bin");
#if AFATFS_JOURNAL_RAM_RECORDS == 0
    exerciseRuntimeJournalCorruption(); // Needs a runtime read of an undo record.
#endif
}

#if defined(AFATFS_ENABLE_JOURNAL) && AFATFS_JOURNAL_COMMIT_INTERVAL > 1
static uint8_t lazyPattern(unsigned offset)
{
    return (uint8_t)(offset * 13u + 5u);
}

// Appends small records without any durability query, so one long journal epoch stays open. Stops after
// cutAfter durable writes (optionally tearing the transfer in flight) or, with 0xFFFFFFFFu, closes the file.
static unsigned lazyLoggerRun(const uint8_t *image, size_t imageBytes, unsigned cutAfter, unsigned tear)
{
    enum {
        prefixBytes = 1024,
        logBytes = 24576
    };
    memcpy(media, image, imageBytes);
    memset(&io, 0, sizeof(io));
    cardPresent = true;
    mount();
    afatfsFilePtr_t file = openFile("lazy.log", "a");
    assert(file);
    unsigned start = writes;
    unsigned written = 0;
    uint8_t record[32];
    for (unsigned n = 0; written < logBytes; n++) {
        assert(n < 2000000);
        if (writes - start >= cutAfter) {
            if (io.pending && io.write && tear) {
                memcpy(
                    media + io.block * SECTOR + (tear == 1 ? 0 : 256), io.writeSnapshot + (tear == 1 ? 0 : 256), 256);
            }
            cardPresent = false;
            afatfs_notifyMediaRemoved();
            return writes - start;
        }
        if (afatfs_getFreeBufferSpace() >= sizeof(record)) {
            for (unsigned index = 0; index < sizeof(record); index++) {
                record[index] = lazyPattern(prefixBytes + written + index);
            }
            written += afatfs_fwrite(file, record, sizeof(record));
        }
        afatfs_poll();
        assert(afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL);
    }
    closeFile(file);
    unmount();
    return writes - start;
}

static unsigned occupiedClusters(void)
{
    unsigned total = 0;
    for (uint32_t index = 2; index < CLUSTERS + 2; index++) {
        total += isOccupied(index);
    }
    return total;
}

static unsigned lazyBaseOccupied;

// Checks the volume after a cut: the log is a consistent prefix, its clusters are exactly the ones allocated
// since the prepared image (no leaked or lost bitmap bits) and the volume stays writable.
static uint32_t lazyVerify(void)
{
    static uint8_t data[1024 + 24576];
    cardPresent = true;
    mount();
    assert(!afatfs_isReadOnly());
    afatfsFilePtr_t file = openFile("lazy.log", "r");
    assert(file);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size >= 1024 && size <= sizeof(data));
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    unsigned logClusters = (unsigned)((stream.fileSize + SECTOR - 1) / SECTOR);
    assert(stream.fileSize >= size && occupiedClusters() == lazyBaseOccupied + logClusters - 2);
    // Appends advance ValidDataLength only at sync/close (as before this change): bytes past it read as zero.
    assert(stream.validSize >= 1024 && stream.validSize <= size);
    readBytes(file, data, size);
    for (unsigned index = 0; index < size; index++) {
        assert(data[index] == (index < stream.validSize ? lazyPattern(index) : 0));
    }
    closeFile(file);
    file = openFile("after.bin", "w");
    assert(file);
    memset(data, 0x5C, 3000);
    writeBytes(file, data, 3000);
    closeFile(file);
    unmount();
    mount();
    file = openFile("after.bin", "r");
    assert(file);
    uint32_t afterSize;
    assert(afatfs_fGetSize(file, &afterSize) && afterSize == 3000);
    readBytes(file, data, 3000);
    for (unsigned index = 0; index < 3000; index++) {
        assert(data[index] == 0x5C);
    }
    closeFile(file);
    unmount();
    return size;
}

static void exerciseLazyCommitPowerCut(void)
{
    enum {
        imageBytes = (PARTITION + VOLUME_SECTORS) * SECTOR
    };
    static uint8_t image[imageBytes];
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("lazy.log", "w");
    assert(file);
    uint8_t prefix[1024];
    for (unsigned index = 0; index < sizeof(prefix); index++) {
        prefix[index] = lazyPattern(index);
    }
    writeBytes(file, prefix, sizeof(prefix));
    closeFile(file);
    unmount();
    memcpy(image, media, imageBytes);
    lazyBaseOccupied = occupiedClusters();
    unsigned total = lazyLoggerRun(image, imageBytes, 0xFFFFFFFFu, 0);
    assert(lazyVerify() == 1024 + 24576);
    unsigned cuts = 0;
    unsigned rolledBack = 0;
    for (unsigned cut = 1; cut < total; cut += 1 + total / 61) {
        for (unsigned tear = 0; tear < 3; tear++) {
            lazyLoggerRun(image, imageBytes, cut, tear);
            rolledBack += lazyVerify() == 1024;
            cuts++;
        }
    }
    printf("lazy journal commit: %u power cuts over %u writes, %u rolled back to the last commit, all consistent\n",
        cuts, total, rolledBack);
}
#endif

#if AFATFS_PREALLOC_CLUSTERS > 1
static unsigned runOccupied(void)
{
    unsigned total = 0;
    for (uint32_t index = 2; index < CLUSTERS + 2; index++) {
        total += isOccupied(index);
    }
    return total;
}

static uint8_t runPattern(uint32_t index, uint8_t seed)
{
    return (uint8_t)(index * 5U + index / 509U + seed);
}

static void runWrite(afatfsFilePtr_t file, uint32_t offset, uint32_t count, uint8_t seed)
{
    uint8_t record[32];
    for (uint32_t done = 0; done < count;) {
        unsigned length = count - done < sizeof(record) ? count - done : sizeof(record);
        for (unsigned index = 0; index < length; index++) {
            record[index] = runPattern(offset + done + index, seed);
        }
        writeBytes(file, record, length);
        done += length;
    }
}

static void runSettle(afatfsFilePtr_t file)
{
    uint32_t position;
    for (unsigned n = 0; !afatfs_ftell(file, &position); n++) {
        assert(n < 200000);
        pump();
    }
}

static void runCheck(const char *name, uint32_t size, uint8_t seed)
{
    static uint8_t check[64 * 1024];
    assert(size <= sizeof(check));
    afatfsFilePtr_t file = openFile(name, "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    assert(stream.fileSize == size && stream.validSize == size);
    readBytes(file, check, size);
    for (uint32_t index = 0; index < size; index++) {
        assert(check[index] == runPattern(index, seed));
    }
    runSettle(file);
    closeFile(file);
}

// exFAT runs: one bitmap write and one entry-set update per run of contiguous clusters; close returns the tail,
// so after every clean close the bitmap holds exactly the clusters of the files' sizes.
static void exerciseExfatRuns(void)
{
    format(false);
    mount();
    // Create the entries first, so directory growth is not counted as file clusters.
    const char *const names[] = {"runs.log", "runa.bin", "runb.bin", "runc.bin"};
    for (unsigned index = 0; index < sizeof(names) / sizeof(names[0]); index++) {
        afatfsFilePtr_t empty = openFile(names[index], "w");
        assert(empty);
        closeFile(empty);
    }
    unsigned base = runOccupied();
    unsigned start = writes;
    afatfsFilePtr_t file = openFile("runs.log", "w");
    assert(file);
    const uint32_t logSize = 37 * SECTOR + 100;
    runWrite(file, 0, logSize, 1);
    runSettle(file);
    closeFile(file);
    unsigned logWrites = writes - start;
    assert(runOccupied() == base + 38);
    runCheck("runs.log", logSize, 1);

    // Two interleaved writers: the second one's run ends the first one's contiguity, which then converts to a
    // FAT chain at its next allocation, after consuming its whole run.
    afatfsFilePtr_t first = openFile("runa.bin", "w");
    afatfsFilePtr_t second = openFile("runb.bin", "w");
    assert(first && second);
    const uint32_t pairSize = 41 * SECTOR + 7;
    for (uint32_t offset = 0; offset < pairSize; offset += 300) {
        unsigned length = pairSize - offset < 300 ? pairSize - offset : 300;
        runWrite(first, offset, length, 2);
        runWrite(second, offset, length, 3);
    }
    runSettle(second);
    closeFile(second);
    runSettle(first);
    closeFile(first);
    assert(runOccupied() == base + 38 + 2 * 42);
    runCheck("runa.bin", pairSize, 2);
    runCheck("runb.bin", pairSize, 3);

    // Truncate inside a held run, append past it, overwrite inside, reopen and append again.
    file = openFile("runc.bin", "w");
    assert(file);
    runWrite(file, 0, 3 * SECTOR + 10, 4);
    const uint32_t cut = 2 * SECTOR + 5;
    assert(afatfs_fseek(file, (int32_t)cut, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    runSettle(file);
    completed = false;
    assert(afatfs_ftruncate(file, fileDone, &callbackContext));
    waitDone();
    runWrite(file, cut, 30 * SECTOR, 4);
    assert(afatfs_fseek(file, 100, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    runSettle(file);
    runWrite(file, 100, 300, 4);
    runSettle(file);
    closeFile(file);
    uint32_t cSize = cut + 30 * SECTOR;
    file = openFile("runc.bin", "a");
    assert(file);
    runWrite(file, cSize, 5 * SECTOR + 3, 4);
    cSize += 5 * SECTOR + 3;
    runSettle(file);
    closeFile(file);
    assert(runOccupied() == base + 38 + 2 * 42 + (cSize + SECTOR - 1) / SECTOR);
    unmount();
    mount();
    runCheck("runc.bin", cSize, 4);
    runCheck("runs.log", logSize, 1);
    assert(runOccupied() == base + 38 + 2 * 42 + (cSize + SECTOR - 1) / SECTOR);
    unmount();
    printf("exFAT cluster runs: logger (%u writes for 38 clusters), two writers, truncate, overwrite and append: "
           "passed\n",
        logWrites);
}
#endif

static void exerciseJournalPowerOff(void)
{
    unsigned savedDelay = ioDelay;
    const unsigned delays[] = {1, 7, 31};
    for (unsigned n = 0; n < sizeof(delays) / sizeof(delays[0]); n++) {
        format(false);
        ioDelay = delays[n];
        mount();
        afatfsFilePtr_t file = openFile("AFATFS.JNL", "r");
        assert(file);
        afatfsDirEntry_t stream;
        fileInfoWait(file, &stream);
        uint32_t sector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
        uint32_t sectors = (uint32_t)stream.fileSize / SECTOR;
        closeFile(file);
        exerciseConcurrentPowerOff("existing.bin", sector, sectors);
    }
    ioDelay = savedDelay;
}

typedef struct {
    sdcard_operationCompleteCallback_c callback;
    sdcardBlockOperation_e operation;
    uint32_t block;
    uint32_t user;
    uint8_t *buffer;
} retiredCompletion_t;

static void replayRetiredCompletion(const retiredCompletion_t *retired)
{
    if (retired->callback) {
        // A backend may deliver a queued software ACK after cancellation. It may
        // no longer access old buffers or perform the old physical transfer.
        retired->callback(retired->operation, retired->block, retired->buffer, retired->user);
        retired->callback(retired->operation, retired->block, NULL, retired->user);
    }
}

static retiredCompletion_t removeTestCard(unsigned tear, afatfsFilePtr_t oldHandle)
{
    retiredCompletion_t retired = {0};
    if (io.pending) {
        retired.callback = io.callback;
        retired.operation = io.write ? SDCARD_BLOCK_OPERATION_WRITE : SDCARD_BLOCK_OPERATION_READ;
        retired.block = io.block;
        retired.user = io.user;
        retired.buffer = io.buffer;
        if (io.write && tear) {
            unsigned start = tear == 1 ? 0 : 256;
            memcpy(media + io.block * SECTOR + start, io.writeSnapshot + start, 256);
        }
    }
    cardPresent = false;
    afatfs_notifyMediaRemoved();
    assert(!io.pending && afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_REMOVED);
    assert(afatfs_getLastError() == AFATFS_ERROR_MEDIA_REMOVED);
    unsigned savedReads = reads;
    unsigned savedWrites = writes;
    unsigned savedSubmitted = submittedWrites;
    for (unsigned n = 0; n < 16; n++) {
        replayRetiredCompletion(&retired);
        afatfs_poll();
        assert(!afatfs_destroy(false) && !afatfs_flush());
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        uint8_t byte = 0xC9;
        if (oldHandle) {
            assert(afatfs_fwrite(oldHandle, &byte, 1) == 0 && afatfs_fread(oldHandle, &byte, 1) == 0);
            afatfs_fprefetch(oldHandle);
            afatfs_fputc(oldHandle, byte);
            assert(afatfs_fseek(oldHandle, 0, AFATFS_SEEK_SET, NULL, NULL) == AFATFS_OPERATION_FAILURE);
            assert(!afatfs_fsync(oldHandle, NULL, NULL) && !afatfs_ftruncate(oldHandle, NULL, NULL));
        }
        assert(!afatfs_fopen("ABSENT.BIN", "w", NULL, NULL) && !afatfs_mkdir("ABSENT", NULL, NULL));
        assert(!afatfs_chdir(NULL));
        assert(!io.pending && reads == savedReads && writes == savedWrites && submittedWrites == savedSubmitted);
        assert(afatfs_getLastError() == AFATFS_ERROR_MEDIA_REMOVED);
    }
    return retired;
}

static void mountReinsertedCard(const retiredCompletion_t *retired)
{
    cardPresent = true;
    afatfs_init();
    for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY; n++) {
        assert(n < 200000 && !afatfs_isIdle() && !afatfs_canPowerOff());
        afatfsError_e error = afatfs_getLastError();
        replayRetiredCompletion(retired);
        assert(afatfs_getLastError() == error);
        pump();
    }
    assert(!afatfs_canPowerOff());
}

static void removalCloseDone(void *user)
{
    ++*(unsigned *)user;
}

typedef enum {
    REMOVE_INIT,
    REMOVE_PREFETCH,
    REMOVE_DATA,
    REMOVE_JOURNAL_READ,
    REMOVE_UNDO,
    REMOVE_RECORD,
    REMOVE_PUBLISH,
    REMOVE_COMMIT,
    REMOVE_RELEASE,
    REMOVE_CLEAN,
    REMOVE_STOPPING,
    REMOVE_STOPPED,
    REMOVE_RECOVERY_READ,
    REMOVE_RECOVERY_WRITE
} removalPoint_e;

static bool removalPointMatches(removalPoint_e point, uint32_t journalSector, uint32_t journalSectors)
{
    if (point == REMOVE_STOPPED) {
        return afatfs_canPowerOff();
    }
    if (point == REMOVE_STOPPING) {
        return afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_STOPPING;
    }
    if (!io.pending) {
        return false;
    }
    bool journal = io.block >= journalSector && io.block - journalSector < journalSectors;
    const uint8_t *bytes = io.writeSnapshot;
    switch (point) {
        case REMOVE_JOURNAL_READ:
        case REMOVE_RECOVERY_READ:
            return !io.write && journal;
        case REMOVE_DATA:
            return io.write && !journal && bytes[0] == 0x8F;
        case REMOVE_UNDO:
            return io.write && journal && memcmp(bytes, "AFJNL002", 8) && memcmp(bytes, "AFUNDO02", 8);
        case REMOVE_RECORD:
            return io.write && journal && !memcmp(bytes, "AFUNDO02", 8);
        case REMOVE_PUBLISH:
            return io.write && journal && !memcmp(bytes, "AFJNL002", 8) && get32(bytes + 20) && get32(bytes + 16);
        case REMOVE_COMMIT:
            return io.write && journal && !memcmp(bytes, "AFJNL002", 8) && !get32(bytes + 20) && get32(bytes + 24);
        case REMOVE_RELEASE:
            return io.write && journal && !memcmp(bytes, "AFJNL002", 8) && !get32(bytes + 24);
        case REMOVE_CLEAN:
            return io.write && io.block == PARTITION && !(bytes[106] & 2);
        case REMOVE_RECOVERY_WRITE:
            return io.write && !journal && io.block != PARTITION;
        default:
            return false;
    }
}

static void verifyRemovalPattern(const char *name, unsigned length, uint8_t expected)
{
    afatfsFilePtr_t file = openFile(name, "r");
    assert(file);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size == length);
    uint8_t data[2000];
    assert(length <= sizeof(data));
    readBytes(file, data, length);
    for (unsigned n = 0; n < length; n++) {
        assert(data[n] == expected);
    }
    closeFile(file);
}

static void exerciseExFatMediaRemoval(void)
{
    enum {
        imageBytes = (PARTITION + VOLUME_SECTORS) * SECTOR
    };
    static uint8_t original[imageBytes];
    static uint8_t replacement[imageBytes];
    static uint8_t withdrawn[imageBytes];
    uint32_t journalSector = 0;
    uint32_t journalSectors = 0;
    for (unsigned card = 0; card < 2; card++) {
        format(false);
        mount();
        afatfsFilePtr_t file = openFile("SAFE.BIN", "w");
        assert(file);
        uint8_t data[1200];
        memset(data, card ? 0x4D : 0x7E, sizeof(data));
        writeBytes(file, data, sizeof(data));
        closeFile(file);
        file = openFile("AFATFS.JNL", "r");
        assert(file);
        afatfsDirEntry_t stream;
        fileInfoWait(file, &stream);
        if (!card) {
            journalSector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
            journalSectors = (uint32_t)stream.fileSize / SECTOR;
        }
        closeFile(file);
        unmount();
        memcpy(card ? replacement : original, media, imageBytes);
    }
    char name[256];
    memset(name, 'm', 251);
    memcpy(name + 251, ".bin", 5);
    unsigned cases = 0;
    unsigned recoveredHandoffs = 0;
    for (unsigned point = REMOVE_INIT; point <= REMOVE_RECOVERY_WRITE; point++) {
#if AFATFS_JOURNAL_RAM_RECORDS > 0
        if (point == REMOVE_JOURNAL_READ) {
            continue; // No runtime record read to interrupt: the epoch's record targets stay in RAM.
        }
#endif
        for (unsigned tear = 0; tear < 3; tear++) {
            for (unsigned otherCard = 0; otherCard < 2; otherCard++) {
                memcpy(media, original, imageBytes);
                cardPresent = true;
                endWriteBusy = 0;
                afatfsFilePtr_t handle = NULL;
                unsigned closeCount = 0;
                if (point == REMOVE_INIT) {
                    afatfs_init();
                    afatfs_poll();
                    assert(io.pending && !io.write);
                } else {
                    mount();
                    handle = openFile(name, "w");
                    assert(handle);
                    uint8_t data[2000];
                    memset(data, 0x8F, sizeof(data));
                    writeBytes(handle, data, sizeof(data));
                    for (unsigned n = 0; !afatfs_flush(); n++) {
                        assert(n < 200000);
                        pump();
                    }
                    if (point == REMOVE_PREFETCH) {
                        afatfsFilePtr_t reader = openFile("SAFE.BIN", "r");
                        assert(reader);
                        afatfs_fprefetch(reader);
                        assert(io.pending && !io.write);
                    } else {
                        assert(afatfs_fclose(handle, removalCloseDone, &closeCount));
                        endWriteBusy = point == REMOVE_STOPPING ? 8 : 0;
                        removalPoint_e wanted = point >= REMOVE_RECOVERY_READ ? REMOVE_COMMIT : (removalPoint_e)point;
                        for (unsigned n = 0; !removalPointMatches(wanted, journalSector, journalSectors); n++) {
                            assert(n < 200000 && !afatfs_canPowerOff());
                            bool done = afatfs_destroy(false);
                            assert(!done || wanted == REMOVE_STOPPED);
                        }
                    }
                }
                if (point == REMOVE_RELEASE) {
                    assert(!(media[PARTITION * SECTOR + 106] & 2)); // Ownership cannot be released before the boot ACK.
                } else if (point == REMOVE_CLEAN) {
                    const uint8_t *header = media + journalSector * SECTOR;
                    if ((int32_t)(get32(header + SECTOR + 8) - get32(header + 8)) > 0) {
                        header += SECTOR;
                    }
                    assert(get32(header + 24) == 1 && !get32(header + 20) && !get32(header + 16));
                }
                retiredCompletion_t retired = removeTestCard(tear, handle);
                if (point >= REMOVE_RECOVERY_READ) {
                    cardPresent = true;
                    afatfs_init();
                    for (unsigned n = 0; !removalPointMatches((removalPoint_e)point, journalSector, journalSectors);
                        n++) {
                        assert(n < 200000 && !afatfs_canPowerOff());
                        pump();
                    }
                    retired = removeTestCard(tear, NULL); // Replay must survive another removal.
                }
                unsigned savedCloseCount = closeCount;
                memcpy(withdrawn, media, imageBytes);
                if (otherCard) {
                    memcpy(media, replacement, imageBytes);
                    cardPresent = true;
                    for (unsigned n = 0; n < 16; n++) {
                        afatfs_poll();
                        sdcard_poll();
                        assert(!afatfs_canPowerOff() && !io.pending);
                    }
                    assert(!memcmp(media, replacement, imageBytes)); // No old write may reach the new card.
                    mountReinsertedCard(&retired);
                    assert(!afatfs_isReadOnly());
                    verifyRemovalPattern("SAFE.BIN", 1200, 0x4D);
                    assert(!openFile(name, "r"));
                    afatfsFilePtr_t fresh = openFile("NEW.BIN", "w");
                    assert(fresh);
                    uint8_t byte = 0xB3;
                    writeBytes(fresh, &byte, 1);
                    closeFile(fresh);
                    unmount();
                    memcpy(media, withdrawn, imageBytes);
                }
                bool previousHandoffGuard = point == REMOVE_CLEAN && tear != 1;
                if (previousHandoffGuard) {
                    // Interrupt the formerly read-only handoff recovery once more.
                    cardPresent = true;
                    afatfs_init();
                    for (unsigned n = 0; !removalPointMatches(REMOVE_RECOVERY_READ, journalSector, journalSectors);
                        n++) {
                        assert(n < 200000 && !afatfs_canPowerOff());
                        pump();
                    }
                    retired = removeTestCard(0, NULL);
                }
                mountReinsertedCard(&retired);
                assert(!afatfs_isReadOnly());
                verifyRemovalPattern("SAFE.BIN", 1200, 0x7E);
                if (savedCloseCount) {
                    verifyRemovalPattern(name, 2000, 0x8F);
                }
                assert(closeCount == savedCloseCount); // No cancelled application callback can revive.
                if (previousHandoffGuard) {
                    afatfsFilePtr_t resumed = openFile("RESUME.BIN", "w");
                    assert(resumed);
                    uint8_t data[73];
                    memset(data, 0xA5, sizeof(data));
                    writeBytes(resumed, data, sizeof(data));
                    closeFile(resumed);
                    assert(!afatfs_canPowerOff());
                    recoveredHandoffs++;
                }
                unmount();
                if (previousHandoffGuard) {
                    mount();
                    assert(!afatfs_isReadOnly());
                    verifyRemovalPattern("RESUME.BIN", 73, 0xA5);
                    verifyRemovalPattern("SAFE.BIN", 1200, 0x7E);
                    if (savedCloseCount) {
                        verifyRemovalPattern(name, 2000, 0x8F);
                    }
                    unmount();
                }
                cases++;
            }
        }
    }
    assert(cases == (AFATFS_JOURNAL_RAM_RECORDS > 0 ? 78 : 84) && recoveredHandoffs == 4);
    printf("exFAT media removal: %u same/replacement-card cases, %u formerly read-only handoffs recovered writable\n",
        cases, recoveredHandoffs);
}
static uint32_t fixtureCrc32(const uint8_t *bytes, unsigned length)
{
    uint32_t crc = UINT32_MAX;
    while (length--) {
        crc ^= *bytes++;
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xEDB88320) : 0);
        }
    }
    return ~crc;
}

static void exerciseUntrustedHandoffs(void)
{
    enum {
        imageBytes = (PARTITION + VOLUME_SECTORS) * SECTOR
    };
    static uint8_t baseline[imageBytes];
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("SAFE.BIN", "w");
    assert(file);
    uint8_t data[1200];
    memset(data, 0x76, sizeof(data));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    file = openFile("AFATFS.JNL", "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    uint32_t journalSector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
    closeFile(file);
    unmount();
    memcpy(baseline, media, imageBytes);
    const uint8_t *headers = baseline + journalSector * SECTOR;
    unsigned latest = (int32_t)(get32(headers + SECTOR + 8) - get32(headers + 8)) > 0 ? 1 : 0;
    assert(!get32(headers + latest * SECTOR + 24) && get32(headers + (latest ^ 1) * SECTOR + 24));
    for (unsigned kind = 0; kind < 8; kind++) {
        memcpy(media, baseline, imageBytes);
        if (kind != 4) {
            media[PARTITION * SECTOR + 106] |= 2;
        }
        if (kind == 1) {
            uint8_t *safeSet = cluster(5) + 8 * 32;
            assert(safeSet[0] == EXFAT_DIR_FILEDIR && safeSet[66] == 'S');
            safeSet[2] ^= 0x5A; // An interrupted external metadata update, invisible to the private log.
        }
        for (unsigned slot = 0; slot < 2; slot++) {
            uint8_t *header = media + (journalSector + slot) * SECTOR;
            if (kind == 2) {
                put32(header + 28, get32(header + 28) ^ 1); // CRC-valid geometry/volume mismatch.
            }
            if (kind == 3) {
                header[200] ^= 0x5A;
                continue;
            } // Neither header has a valid CRC.
            if (kind == 4 || kind == 5) {
                put32(header + 20, 1);
                put32(header + 24, kind == 4 ? 1 : 0);
                put32(header + 16, 0);
            }
            if (kind == 6) {
                put32(header + 20, 0);
                put32(header + 24, 1);
                put32(header + 16, 1);
            }
            if (kind == 7 && slot != latest) {
                put32(header + 20, 1);
                put32(header + 24, 1);
                put32(header + 16, 1); // Older owned log must not override a released latest header.
            }
            put32(header + 508, fixtureCrc32(header, 508));
        }
        unsigned beforeWrites = writes;
        unsigned beforeSubmitted = submittedWrites;
        mount();
        assert(afatfs_isReadOnly() && afatfs_getLastError() == AFATFS_ERROR_RECOVERY_REQUIRED);
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(!openFile("UNSAFE.BIN", "w"));
        for (unsigned n = 0; !afatfs_destroy(false); n++) {
            assert(n < 200000);
        }
        assert(writes == beforeWrites && submittedWrites == beforeSubmitted && !io.pending);
        assert((media[PARTITION * SECTOR + 106] & 2) == (kind == 4 ? 0 : 2));
    }
    puts("untrusted handoff: 8 legacy/external/invalid-journal cases stayed read-only with zero writes");
}

static void exerciseConcurrent(void)
{
    format(false);
    mount();
    pendingOpen_t a = {0};
    pendingOpen_t b = {0};
    assert(afatfs_fopen("first parallel file.txt", "w", concurrentOpen, &a));
    assert(afatfs_fopen("second parallel file.txt", "w", concurrentOpen, &b));
    for (unsigned n = 0; !a.done || !b.done; n++) {
        assert(n < 200000);
        pump();
    }
    assert(a.file && b.file);
    uint8_t one[1700];
    uint8_t two[1700];
    memset(one, 0x17, sizeof(one));
    memset(two, 0x29, sizeof(two));
    unsigned x = 0;
    unsigned y = 0;
    for (unsigned n = 0; x < sizeof(one) || y < sizeof(two); n++) {
        assert(n < 200000);
        x += afatfs_fwrite(a.file, one + x, sizeof(one) - x);
        y += afatfs_fwrite(b.file, two + y, sizeof(two) - y);
        pump();
    }
    uint32_t size;
    while (!afatfs_fGetSize(a.file, &size) || !afatfs_fGetSize(b.file, &size)) {
        pump();
    }
    for (unsigned n = 0; !afatfs_flush(); n++) {
        assert(n < 200000);
        pump();
    }
    uint32_t tails = 2 * (SECTOR - sizeof(one) % SECTOR);
    uint32_t available = afatfs_getFreeBufferSpace();
    assert(available >= tails && available % SECTOR == tails % SECTOR);
    assert(afatfs_getFileFreeBufferSpace(a.file) == available - tails / 2);
    assert(afatfs_getFileFreeBufferSpace(b.file) == available - tails / 2);
    assert(afatfs_getFileFreeBufferSpace(NULL) == 0);
    closeFile(a.file);
    closeFile(b.file);
    unmount();
    mount();
    afatfsFilePtr_t file = openFile("first parallel file.txt", "r");
    assert(file);
    readBytes(file, two, sizeof(two));
    assert(afatfs_getFileFreeBufferSpace(file) == 0);
    for (unsigned n = 0; n < sizeof(two); n++) {
        assert(two[n] == 0x17);
    }
    closeFile(file);
    file = openFile("second parallel file.txt", "r");
    assert(file);
    readBytes(file, one, sizeof(one));
    for (unsigned n = 0; n < sizeof(one); n++) {
        assert(one[n] == 0x29);
    }
    closeFile(file);
    unmount();
    puts("exFAT concurrent creation and allocation: passed");
}
static void exerciseUnsupportedMetadata(void)
{
    format(false);
    uint8_t *set = cluster(5) + 64;
    exFatStreamEntry_t *stream = (exFatStreamEntry_t *)(set + 32);
    stream->dataSize = (uint64_t)UINT32_MAX + 1;
    ((exFatFileEntry_t *)set)->checksum = checksum(set, 96);
    uint8_t saved[96];
    memcpy(saved, set, sizeof(saved));
    mount();
    assert(!openFile("existing.bin", "w")); // Never create a duplicate of an unsupported file.
    assert(!openFile("existing.bin", "r"));
    unmount();
    assert(memcmp(saved, set, sizeof(saved)) == 0);
    format(false);
    cluster(500)[0] ^= 1; // Up-case bytes no longer match their directory checksum.
    afatfs_init();
    for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL; n++) {
        assert(n < 10000);
        afatfs_poll();
    }
    assert(afatfs_getLastError() == AFATFS_ERROR_BAD_FILESYSTEM_HEADER);
    assert(!afatfs_destroy(false) && !afatfs_canPowerOff());
    assert(afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_FATAL);
    while (io.pending) {
        sdcard_poll();
    }
    assert(afatfs_destroy(true));
    puts("exFAT unsupported metadata and up-case corruption: passed");
}
static void exerciseDirtyMount(void)
{
    format(false);
    media[PARTITION * SECTOR + 106] |= 2;
    mount();
    assert(afatfs_isReadOnly() && afatfs_getLastError() == AFATFS_ERROR_RECOVERY_REQUIRED);
    assert(afatfs_getFreeBufferSpace() == 0);
    afatfsFilePtr_t file = openFile("existing.bin", "r");
    assert(file);
    assert(afatfs_getFileFreeBufferSpace(file) == 0);
    assert(!afatfs_ftruncate(file, fileDone, &callbackContext));
    assert(!afatfs_funlink(file, done, &callbackContext));
    assert(!openFile("denied.bin", "w"));
    completed = false;
    assert(afatfs_mkdir("denied dir", fileDone, &callbackContext));
    waitDone();
    assert(!opened);
    completed = false;
    assert(afatfs_fsync(file, fileDone, &callbackContext));
    waitDone();
    closeFile(file);
    for (unsigned n = 0; !afatfs_destroy(false); n++) {
        assert(n < 200000);
    }
    assert(writes == 0 && (media[PARTITION * SECTOR + 106] & 2));
    puts("exFAT dirty mount is read-only and preserves VolumeDirty: passed");
}

static void exerciseSync(void)
{
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("synced.bin", "w");
    assert(file);
    uint8_t data[777];
    memset(data, 0x67, sizeof(data));
    writeBytes(file, data, sizeof(data));
    completed = false;
    assert(afatfs_fsync(file, fileDone, &callbackContext));
    waitDone();
    assert(opened == file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    assert(stream.fileSize == sizeof(data) && stream.validSize == sizeof(data));
    closeFile(file);
    file = openFile("abort.bin", "w");
    assert(file);
    assert(afatfs_fwrite(file, data, 1) == 0); // Allocate asynchronously, then stop without accepting data.
    uint32_t size;
    assert(!afatfs_fGetSize(file, &size) && afatfs_getFileFreeBufferSpace(file) == 0);
    while (!afatfs_fGetSize(file, &size)) {
        pump();
    }
    assert(size == 0);
    closeFile(file);
    unmount();
    mount();
    file = openFile("abort.bin", "r");
    assert(file);
    fileInfoWait(file, &stream);
    assert(stream.fileSize == 0 && stream.firstCluster == 0);
    closeFile(file);
    file = openFile("synced.bin", "r");
    assert(file);
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x67);
    }
    closeFile(file);
    unmount();
    puts("exFAT fsync and empty preallocation close: passed");
}
static void exerciseInterruptedRecovery(void)
{
    enum {
        imageBytes = (PARTITION + VOLUME_SECTORS) * SECTOR
    };
    static uint8_t baseline[imageBytes];
    static uint8_t interrupted[imageBytes];
    static durableWrite_t mutation[TRACE_CAPACITY];
    static durableWrite_t recovery[TRACE_CAPACITY];
    format(false);
    mount();
    afatfsFilePtr_t file = openFile("AFATFS.JNL", "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    unsigned journalSector = PARTITION + HEAP_OFFSET + stream.firstCluster - 2;
    closeFile(file);
    unmount();
    memcpy(baseline, media, imageBytes);
    captureWrites = mutation;
    captureCount = 0;
    mount();
    file = openFile("existing.bin", "a");
    assert(file);
    uint8_t data[1800];
    memset(data, 0x69, sizeof(data));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    unsigned mutationCount = captureCount;
    captureWrites = NULL;
    memcpy(media, baseline, imageBytes);
    bool found = false;
    for (unsigned n = 0; n < mutationCount; n++) {
        memcpy(media + mutation[n].sector * SECTOR, mutation[n].bytes, SECTOR);
        const uint8_t *header = media + journalSector * SECTOR;
        if (get32(header + SECTOR + 8) > get32(header + 8)) {
            header += SECTOR;
        }
        if (get32(header + 20) && get32(header + 16) >= 2) {
            memcpy(interrupted, media, imageBytes);
            found = true;
        }
    }
    assert(found);
    memcpy(media, interrupted, imageBytes);
    captureWrites = recovery;
    captureCount = 0;
    mount();
    assert(!afatfs_isReadOnly());
    unsigned recoveryCount = captureCount;
    captureWrites = NULL;
    assert(recoveryCount >= 3);
    unmount();
    unsigned cuts = 0;
    for (unsigned prefix = 0; prefix <= recoveryCount; prefix++) {
        for (unsigned mode = 0; mode < (prefix < recoveryCount ? 3U : 1U); mode++) {
            memcpy(media, interrupted, imageBytes);
            for (unsigned n = 0; n < prefix; n++) {
                memcpy(media + recovery[n].sector * SECTOR, recovery[n].bytes, SECTOR);
            }
            if (mode) {
                unsigned start = mode == 1 ? 0 : 256;
                memcpy(media + recovery[prefix].sector * SECTOR + start, recovery[prefix].bytes + start, 256);
            }
            mount();
            assert(!afatfs_isReadOnly());
            file = openFile("existing.bin", "r");
            assert(file);
            readBytes(file, data, 700);
            for (unsigned n = 0; n < 700; n++) {
                assert(data[n] == (n < 500 ? 0xAB : 0));
            }
            closeFile(file);
            unmount();
            cuts++;
        }
    }
    for (unsigned damaged = 0; damaged < 3; damaged++) {
        memcpy(media, interrupted, imageBytes);
        if (damaged == 0) {
            media[journalSector * SECTOR + 200] ^= 0x5A;
            media[(journalSector + 1) * SECTOR + 200] ^= 0x5A;
        } else {
            media[(journalSector + (damaged == 1 ? 2 : 3)) * SECTOR + 200] ^= 0x5A;
        }
        writes = 0;
        mount();
        assert(afatfs_isReadOnly() && writes == 0);
        assert(afatfs_getLastError() == AFATFS_ERROR_RECOVERY_REQUIRED);
        // Keep the dirty marker: guarded shutdown must not bless an invalid log.
        for (unsigned n = 0; !afatfs_destroy(false); n++) {
            assert(n < 200000);
        }
        assert(writes == 0 && !io.pending);
    }
    const backendFailure_e failures[] = {FAIL_READ_CALLBACK, FAIL_READ_SUBMIT, FAIL_WRITE_CALLBACK, FAIL_WRITE_SUBMIT};
    for (unsigned f = 0; f < sizeof(failures) / sizeof(failures[0]); f++) {
        memcpy(media, interrupted, imageBytes);
        backendFailure.kind = failures[f];
        backendFailure.hits = 0;
        backendFailure.journalSector = journalSector;
        backendFailure.journalSectors = get32(interrupted + journalSector * SECTOR + 36);
        if (failures[f] == FAIL_READ_CALLBACK || failures[f] == FAIL_READ_SUBMIT) {
            backendFailure.target = TARGET_JOURNAL_READ;
        } else {
            backendFailure.target = TARGET_PREFETCH;
            backendFailure.sector = recovery[0].sector; // The first metadata sector restored by replay.
        }
        afatfs_init();
        for (unsigned n = 0; backendFailure.hits < 3; n++) {
            assert(n < 200000);
            assert(!afatfs_destroy(false)); // Must not discard an in-progress recovery.
            assert(afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_INITIALIZATION);
            assert(!afatfs_isIdle() && !afatfs_canPowerOff());
            pump();
        }
        backendFailure.kind = FAIL_NONE;
        for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY; n++) {
            assert(n < 200000 && !afatfs_canPowerOff());
            pump();
        }
        assert(!afatfs_isReadOnly());
        file = openFile("existing.bin", "r");
        assert(file);
        readBytes(file, data, 700);
        for (unsigned n = 0; n < 700; n++) {
            assert(data[n] == (n < 500 ? 0xAB : 0));
        }
        closeFile(file);
        unmount();
    }
    printf(
        "exFAT interrupted recovery: %u cuts, 3 damaged-log guards and 4 backend failure/retry cases passed\n", cuts);
}

static void exerciseFatMediaRemoval(void)
{
    for (unsigned point = 0; point < 2; point++) {
        mount();
        uint8_t expectedSource[2000];
        uint8_t data[2000];
        afatfsFilePtr_t source = openFile("PWRREAD.BIN", "r");
        assert(source);
        readBytes(source, expectedSource, sizeof(expectedSource));
        closeFile(source);
        afatfsFilePtr_t writer = openFile("FMEDIA.BIN", "w");
        assert(writer);
        memset(data, 0x77, sizeof(data));
        writeBytes(writer, data, sizeof(data));
        closeFile(writer);
        unmount();
        mount();
        source = openFile("PWRREAD.BIN", "r");
        assert(source);
        writer = openFile("FMEDIA.BIN", "r+");
        assert(writer);
        memset(data, 0x69, sizeof(data));
        unsigned count = point ? SECTOR : 16;
        unsigned accepted = 0;
        for (unsigned n = 0; accepted < count; n++) {
            assert(n < 200000);
            accepted += afatfs_fwrite(writer, data + accepted, count - accepted);
            if (accepted < count) {
                pump();
            }
        }
        if (!point) {
            for (unsigned n = 0; !afatfs_flush(); n++) {
                assert(n < 200000);
                pump();
            }
            afatfs_fprefetch(source);
            assert(io.pending && !io.write);
        } else {
            for (unsigned n = 0; !(io.pending && io.write && io.writeSnapshot[0] == 0x69); n++) {
                assert(n < 200000);
                pump();
            }
        }
        retiredCompletion_t retired = removeTestCard(point ? 1 : 0, writer);
        mountReinsertedCard(&retired);
        source = openFile("PWRREAD.BIN", "r");
        assert(source);
        readBytes(source, data, sizeof(data));
        assert(!memcmp(data, expectedSource, sizeof(data)));
        closeFile(source);
        writer = openFile("FMEDIA.BIN", "r");
        assert(writer);
        uint32_t size;
        assert(afatfs_fGetSize(writer, &size) && size == sizeof(data));
        readBytes(writer, data, sizeof(data));
        for (unsigned n = 0; n < sizeof(data); n++) {
            assert(data[n] == (point && n < 256 ? 0x69 : 0x77));
        }
        closeFile(writer);
        unmount();
    }
    puts("FAT media removal: 2 pending prefetch/data-write reinsertion cases passed");
}

#if ASYNCFS_ENABLE_FATFS_API
static afatfsError_e apiResult;
static void apiDone(afatfsError_e result, void *user)
{
    assert(user == &callbackContext);
    apiResult = result;
    completed = true;
}
static void waitRequest(afatfsRequest_t *request, afatfsError_e expected)
{
    for (unsigned n = 0; !request->complete; n++) {
        assert(n < 1000000 && !afatfs_canPowerOff() && !afatfs_isIdle());
        afatfs_poll();
        assert(afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL);
    }
    if (!completed || apiResult != expected || request->result != expected) {
        fprintf(stderr, "request %u phase %u: expected %u, callback %u, result %u\n", request->operation,
            request->phase, expected, apiResult, request->result);
    }
    assert(completed && apiResult == expected && request->result == expected);
}
#define API_TEST(call, expected)                                                                                       \
    do {                                                                                                               \
        completed = false;                                                                                             \
        assert(call);                                                                                                  \
        waitRequest(&request, expected);                                                                               \
    } while (0)
static uint32_t forwarded;
static unsigned forwardPauses;
static uint32_t consumeBytes(const uint8_t *data, uint32_t size, void *user)
{
    assert(user == &callbackContext);
    if (forwardPauses) {
        forwardPauses--;
        return 0;
    }
    uint32_t count = size < 37 ? size : 37;
    for (unsigned n = 0; n < count; n++) {
        assert(data[n] == (uint8_t)((forwarded + n) * 13));
    }
    forwarded += count;
    return count;
}
static void exerciseNewApi(bool exfat)
{
    afatfsRequest_t request;
    afatfsFileInfo_t info;
    afatfsVolumeInfo_t volume;
    afatfsDirectory_t dir;
    uint8_t data[4097];
    for (unsigned n = 0; n < sizeof(data); n++) {
        data[n] = (uint8_t)(n * 13);
    }
    afatfsFilePtr_t file;
    API_TEST(afatfs_open(&request, "RESULT.BIN", "x+", &file, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(file);
    API_TEST(afatfs_write(&request, file, data, sizeof(data), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(request.transferred == sizeof(data));
    API_TEST(afatfs_sync(&request, file, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!io.pending);
    API_TEST(afatfs_truncate(&request, file, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    completed = false;
    assert(afatfs_fseek(file, 1024, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    API_TEST(afatfs_truncate(&request, file, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    completed = false;
    assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    uint8_t actual[4097];
    API_TEST(afatfs_read(&request, file, actual, sizeof(actual), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(request.transferred == 1024 && !memcmp(actual, data, 1024));
    API_TEST(afatfs_close(&request, file, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "RESULT.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    if (exfat) {
        API_TEST(afatfs_chmod(&request, "AFATFS.JNL", 0, FAT_FILE_ATTRIBUTE_READ_ONLY, apiDone, &callbackContext),
            AFATFS_ERROR_DENIED);
    } else if (afatfs_getContiguousFreeSpace()) {
        API_TEST(afatfs_chmod(&request, "FREESPAC.E", 0, FAT_FILE_ATTRIBUTE_READ_ONLY, apiDone, &callbackContext),
            AFATFS_ERROR_DENIED);
    }
    file = openFile("TCLIP.BIN", "x+");
    assert(file);
    assert(!openFile("TCLIP.BIN", "x"));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    API_TEST(afatfs_utime(&request, "TCLIP.BIN", 0x58221883, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_chmod(&request, "TCLIP.BIN", 0, FAT_FILE_ATTRIBUTE_ARCHIVE, apiDone, &callbackContext),
        AFATFS_ERROR_NONE);
    file = openFile("TCLIP.BIN", "r+");
    assert(file);
    const unsigned targets[] = {4097, 4096, 2048, 1537, 1024, 513, 512, 1, 0};
    for (unsigned n = 0; n < sizeof(targets) / sizeof(targets[0]); n++) {
        completed = false;
        assert(afatfs_fseek(file, (int32_t)targets[n], AFATFS_SEEK_SET, fileDone, &callbackContext) !=
            AFATFS_OPERATION_FAILURE);
        waitDone();
        completed = false;
        assert(afatfs_ftruncate(file, fileDone, &callbackContext));
        waitDone();
        uint32_t value;
        assert(afatfs_fGetSize(file, &value) && value == targets[n]);
        assert(afatfs_ftell(file, &value) && value == targets[n]);
        if (n == 1) {
            assert(afatfs_fstat(file, &info) == AFATFS_OPERATION_SUCCESS);
            assert(info.modified != 0x58221883 && (info.attributes & FAT_FILE_ATTRIBUTE_ARCHIVE));
        }
        if (targets[n]) {
            completed = false;
            assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
            waitDone();
            readBytes(file, actual, targets[n]);
            assert(!memcmp(actual, data, targets[n]));
            while (!afatfs_fGetSize(file, &value)) {
                pump();
            }
        }
    }
    writeBytes(file, data, 1200);
    closeFile(file);
    file = openFile("CONTIG.BIN", "as");
    assert(file);
    writeBytes(file, data, sizeof(data));
    completed = false;
    assert(afatfs_fseek(file, 513, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    completed = false;
    assert(afatfs_ftruncate(file, fileDone, &callbackContext));
    waitDone();
    uint32_t clipped;
    assert(afatfs_fGetSize(file, &clipped) && clipped == 513);
    closeFile(file);
    file = openFile("SECOND.BIN", "as");
    assert(file);
    closeFile(file);
    API_TEST(afatfs_unlink(&request, "CONTIG.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "SECOND.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_stat(&request, "TCLIP.BIN", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(info.size == 1200 && !strcmp(info.name, "TCLIP.BIN"));
    API_TEST(afatfs_utime(&request, "TCLIP.BIN", 0x58221883, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_chmod(&request, "TCLIP.BIN", FAT_FILE_ATTRIBUTE_READ_ONLY, FAT_FILE_ATTRIBUTE_READ_ONLY, apiDone,
                 &callbackContext),
        AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "TCLIP.BIN", apiDone, &callbackContext), AFATFS_ERROR_DENIED);
    API_TEST(afatfs_rename(&request, "TCLIP.BIN", "RENAMED.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_stat(&request, "RENAMED.BIN", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(info.size == 1200 && info.modified == 0x58221883 && (info.attributes & FAT_FILE_ATTRIBUTE_READ_ONLY));
    API_TEST(afatfs_stat(&request, "TCLIP.BIN", &info, apiDone, &callbackContext), AFATFS_ERROR_NOT_FOUND);
    API_TEST(afatfs_chmod(&request, "RENAMED.BIN", 0, FAT_FILE_ATTRIBUTE_READ_ONLY, apiDone, &callbackContext),
        AFATFS_ERROR_NONE);
    file = openFile("RENAMED.BIN", "r");
    assert(file);
    forwarded = 0;
    forwardPauses = 3;
    API_TEST(afatfs_forward(&request, file, consumeBytes, &callbackContext, 2000, apiDone, &callbackContext),
        AFATFS_ERROR_NONE);
    assert(forwarded == 1200 && request.transferred == 1200);
    closeFile(file);
    completed = false;
    assert(afatfs_mkdir("RENAMED.BIN", fileDone, &callbackContext));
    waitDone();
    assert(!opened);
    API_TEST(afatfs_opendir(&request, "RENAMED.BIN", &dir, apiDone, &callbackContext), AFATFS_ERROR_DENIED);
    API_TEST(afatfs_findfirst(&request, &dir, &info, ".", "REN*.?IN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(info.name, "RENAMED.BIN"));
    afatfsOperationStatus_e status;
    for (unsigned n = 0; (status = afatfs_findnext(&dir, &info)) == AFATFS_OPERATION_IN_PROGRESS; n++) {
        assert(n < 200000);
        pump();
    }
    assert(status == AFATFS_OPERATION_SUCCESS && !info.name[0]);
    assert(afatfs_rewinddir(&dir) == AFATFS_OPERATION_SUCCESS);
    assert(afatfs_closedir(&dir) == AFATFS_OPERATION_SUCCESS);
    API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_setlabel(&request, "APITEST", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(volume.label, "APITEST"));
    API_TEST(afatfs_setlabel(&request, "", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    file = openFile("ALLOC.BIN", "w+");
    assert(file);
    API_TEST(afatfs_getfree(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    uint32_t before = volume.freeClusters;
    API_TEST(afatfs_expand(&request, file, 1537, false, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size == 0);
    API_TEST(afatfs_expand(&request, file, 1537, true, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_fstat(file, &info) == AFATFS_OPERATION_SUCCESS && info.size == 1537);
    if (exfat) {
        readBytes(file, actual, 1537);
        for (unsigned n = 0; n < 1537; n++) {
            assert(!actual[n]);
        }
        completed = false;
        assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
        waitDone();
    }
    writeBytes(file, data, 1200);
    completed = false;
    assert(afatfs_fseek(file, 512, AFATFS_SEEK_SET, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    completed = false;
    assert(afatfs_ftruncate(file, fileDone, &callbackContext));
    waitDone();
    assert(afatfs_fGetSize(file, &size) && size == 512);
    completed = false;
    assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    readBytes(file, actual, 512);
    assert(!memcmp(actual, data, 512));
    while (!afatfs_fGetSize(file, &size)) {
        pump();
    }
    completed = false;
    assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    completed = false;
    assert(afatfs_ftruncate(file, fileDone, &callbackContext));
    waitDone();
    API_TEST(afatfs_getfree(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(volume.freeClusters == before);
    char workspace[128];
    API_TEST(
        afatfs_printf(&request, file, workspace, sizeof(workspace), apiDone, &callbackContext, "%s %d\n", "hello", 42),
        AFATFS_ERROR_NONE);
    API_TEST(afatfs_puts(&request, file, "second\n", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    completed = false;
    assert(afatfs_rewind(file, fileDone, &callbackContext) != AFATFS_OPERATION_FAILURE);
    waitDone();
    API_TEST(afatfs_gets(&request, file, workspace, sizeof(workspace), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(workspace, "hello 42\n"));
    API_TEST(afatfs_gets(&request, file, workspace, sizeof(workspace), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(workspace, "second\n"));
    closeFile(file);
    completed = false;
    assert(afatfs_mkdir("APIDIR", fileDone, &callbackContext));
    waitDone();
    afatfsFilePtr_t directory = opened;
    assert(directory && afatfs_chdir(directory));
    closeFile(directory);
    file = openFile("CHILD.BIN", "w");
    assert(file);
    writeBytes(file, data, 1);
    closeFile(file);
    char path[128];
    API_TEST(afatfs_getcwd(&request, path, sizeof(path), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(path, "/APIDIR"));
    assert(afatfs_chdir(NULL));
    API_TEST(afatfs_rmdir(&request, "APIDIR", apiDone, &callbackContext), AFATFS_ERROR_NOT_EMPTY);
    API_TEST(afatfs_opendir(&request, "APIDIR", &dir, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_rename(&request, "APIDIR", "APIMOVED", apiDone, &callbackContext), AFATFS_ERROR_DENIED);
    API_TEST(afatfs_rmdir(&request, "APIDIR", apiDone, &callbackContext), AFATFS_ERROR_DENIED);
    assert(afatfs_closedir(&dir) == AFATFS_OPERATION_SUCCESS);
    API_TEST(afatfs_rename(&request, "APIDIR", "APIMOVED", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_rename(&request, "APIMOVED", "APIDIR", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    completed = false;
    assert(afatfs_mkdir("APIDIR", fileDone, &callbackContext));
    waitDone();
    directory = opened;
    assert(afatfs_chdir(directory));
    closeFile(directory);
    API_TEST(afatfs_unlink(&request, "CHILD.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_chdir(NULL));
    API_TEST(afatfs_rmdir(&request, "APIDIR", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "RENAMED.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "ALLOC.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_chdrive(0) == AFATFS_OPERATION_SUCCESS && afatfs_chdrive(1) == AFATFS_OPERATION_FAILURE);
    assert(afatfs_setcp(20127) == AFATFS_OPERATION_SUCCESS && afatfs_setcp(65001) == AFATFS_OPERATION_FAILURE);
    printf(
        "extended API (%s): truncate, metadata, rename, directories, labels, free space, expand and streams passed\n",
        exfat ? "exFAT" : "FAT");
}

// afatfs_mkdir must behave the same on FAT and exFAT: return values, callbacks, handles, errors and listings.
static afatfsFilePtr_t mkdirWait(const char *name)
{
    completed = false;
    opened = NULL;
    assert(afatfs_mkdir(name, fileDone, &callbackContext));
    waitDone();
    return opened;
}
static void fstatWait(afatfsFilePtr_t file, afatfsFileInfo_t *info)
{
    afatfsOperationStatus_e status = afatfs_fstat(file, info);
    for (unsigned n = 0; status == AFATFS_OPERATION_IN_PROGRESS; n++) {
        assert(n < 200000);
        pump();
        status = afatfs_fstat(file, info);
    }
    assert(status == AFATFS_OPERATION_SUCCESS);
}
static void chdirTo(const char *name)
{
    afatfsFilePtr_t directory = mkdirWait(name);
    assert(directory && afatfs_chdir(directory));
    closeFile(directory);
}
static unsigned listDirectory(const char *name, unsigned *directories)
{
    afatfsRequest_t request;
    afatfsDirectory_t directory;
    afatfsFileInfo_t info;
    API_TEST(afatfs_opendir(&request, name, &directory, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    unsigned count = 0;
    *directories = 0;
    for (;;) {
        afatfsOperationStatus_e status = afatfs_readdir(&directory, &info);
        for (unsigned n = 0; status == AFATFS_OPERATION_IN_PROGRESS; n++) {
            assert(n < 200000);
            afatfs_poll();
            status = afatfs_readdir(&directory, &info);
        }
        assert(status == AFATFS_OPERATION_SUCCESS);
        if (!info.name[0]) {
            break;
        }
        // No "." or ".." entries, no stale data from the uninitialized cluster.
        assert(strcmp(info.name, ".") && strcmp(info.name, ".."));
        count++;
        if (info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY) {
            assert(info.size == 0);
            (*directories)++;
        }
    }
    assert(afatfs_closedir(&directory) == AFATFS_OPERATION_SUCCESS);
    return count;
}
static uint32_t freeClusters(void)
{
    afatfsRequest_t request;
    afatfsVolumeInfo_t volume;
    API_TEST(afatfs_getfree(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    return volume.freeClusters;
}

#ifndef TEST_FAT_ONLY
// Independent reader for the exFAT image, used to check what mkdir published.
typedef struct exfatLayout_t {
    uint32_t start;
    uint32_t fatOffset;
    uint32_t heapOffset;
    uint32_t sectorsPerCluster;
    uint32_t rootCluster;
} exfatLayout_t;
static exfatLayout_t exfatLayout(uint32_t start)
{
    const fatVolumeID_t *volume = (const fatVolumeID_t *)(media + start * SECTOR);
    exfatLayout_t layout;
    layout.start = start;
    layout.fatOffset = volume->exFat.fatOffset;
    layout.heapOffset = volume->exFat.clusterHeapOffset;
    layout.sectorsPerCluster = 1U << volume->exFat.sectorsPerClusterShift;
    layout.rootCluster = volume->exFat.rootDirectoryCluster;
    return layout;
}
static uint8_t *exfatClusterData(const exfatLayout_t *layout, uint32_t number)
{
    return media + (layout->start + layout->heapOffset + (number - 2) * layout->sectorsPerCluster) * SECTOR;
}
static uint32_t exfatFatEntry(const exfatLayout_t *layout, uint32_t number)
{
    return get32(media + (layout->start + layout->fatOffset) * SECTOR + number * 4);
}
static uint8_t exfatRoot[65536];
static uint32_t exfatReadRoot(const exfatLayout_t *layout)
{
    uint32_t bytes = 0;
    uint32_t current = layout->rootCluster;
    const uint32_t clusterBytes = layout->sectorsPerCluster * SECTOR;
    while (current >= 2 && current < 0xFFFFFFF7U) {
        assert(bytes + clusterBytes <= sizeof(exfatRoot));
        memcpy(exfatRoot + bytes, exfatClusterData(layout, current), clusterBytes);
        bytes += clusterBytes;
        current = exfatFatEntry(layout, current);
    }
    return bytes;
}
static bool exfatAllocated(const exfatLayout_t *layout, uint32_t rootBytes, uint32_t number)
{
    for (uint32_t offset = 0; offset < rootBytes; offset += 32) {
        if (exfatRoot[offset] != EXFAT_DIR_BITMAP) {
            continue;
        }
        const uint32_t clusterBytes = layout->sectorsPerCluster * SECTOR;
        uint32_t bit = number - 2;
        uint32_t current = get32(exfatRoot + offset + 20);
        for (uint32_t skip = bit / 8 / clusterBytes; skip; skip--) {
            uint32_t next = exfatFatEntry(layout, current);
            current = next ? next : current + 1;
        }
        return (exfatClusterData(layout, current)[bit / 8 % clusterBytes] >> (bit & 7)) & 1;
    }
    assert(false);
    return false;
}
static const uint8_t *exfatFindSet(uint32_t rootBytes, const char *name)
{
    unsigned length = (unsigned)strlen(name);
    for (uint32_t offset = 0; offset + 64 <= rootBytes; offset += 32) {
        const uint8_t *set = exfatRoot + offset;
        if (set[0] != EXFAT_DIR_FILEDIR || set[32] != EXFAT_DIR_STREAM || set[35] != length) {
            continue;
        }
        bool match = offset + (set[1] + 1U) * 32 <= rootBytes;
        for (unsigned n = 0; match && n < length; n++) {
            const uint8_t *unit = set + 64 + n / 15 * 32 + 2 + n % 15 * 2;
            match = unit[0] == (uint8_t)name[n] && unit[1] == 0;
        }
        if (match) {
            return set;
        }
    }
    return NULL;
}
// A new exFAT directory: valid set, one initialized cluster recorded in bitmap and FAT, FAT-like timestamps.
static void checkExfatDirectory(uint32_t start, const char *name, bool empty)
{
    const exfatLayout_t layout = exfatLayout(start);
    const uint32_t clusterBytes = layout.sectorsPerCluster * SECTOR;
    const uint32_t rootBytes = exfatReadRoot(&layout);
    const uint8_t *set = exfatFindSet(rootBytes, name);
    assert(set);
    const exFatFileEntry_t *primary = (const exFatFileEntry_t *)set;
    const exFatStreamEntry_t *stream = (const exFatStreamEntry_t *)(set + 32);
    assert(primary->numOfEntries == 1 + (strlen(name) + 14) / 15);
    assert(primary->checksum == checksum(set, (primary->numOfEntries + 1U) * 32));
    assert(primary->fileAttirb & FAT_FILE_ATTRIBUTE_DIRECTORY);
    assert(primary->creationDate && primary->lastWriteDate == primary->creationDate &&
        primary->lastWriteTime == primary->creationTime);
    assert((stream->flags & 1) && stream->nameHash == nameHash(name));
    assert(stream->dataSize == clusterBytes && stream->fileSize == stream->dataSize);
    assert(exfatAllocated(&layout, rootBytes, stream->firstCluster));
    if (!(stream->flags & 2)) {
        assert(exfatFatEntry(&layout, stream->firstCluster) == 0xFFFFFFFFU);
    }
    // An empty directory's only cluster is initialized: nothing from the free data can appear in it.
    const uint8_t *data = exfatClusterData(&layout, stream->firstCluster);
    for (uint32_t n = 0; empty && n < clusterBytes; n++) {
        assert(data[n] == 0);
    }
}
#endif

// The legacy finder must list FAT and exFAT directories the same way: kinds, names, fields, rewind and end.
typedef struct finderListing_t {
    unsigned files;
    unsigned directories;
    unsigned terminators;
    unsigned volumeLabels;
    unsigned afterTerminator;
    char names[64][32];
    uint32_t sizes[64];
    uint32_t clusters[64];
    uint32_t modified[64];
    uint8_t attributes[64];
    char shortNames[64][FAT_FILENAME_LENGTH];
} finderListing_t;

static void listWithFinder(afatfsFilePtr_t directory, finderListing_t *listing)
{
    afatfsFinder_t finder;
    memset(listing, 0, sizeof(*listing));
    afatfs_findFirst(directory, &finder);
    for (;;) {
        afatfsDirEntry_t *entry;
        afatfsOperationStatus_e status = afatfs_findNext(directory, &finder, &entry);
        for (unsigned n = 0; status == AFATFS_OPERATION_IN_PROGRESS; n++) {
            assert(n < 200000);
            pump();
            status = afatfs_findNext(directory, &finder, &entry);
        }
        assert(status == AFATFS_OPERATION_SUCCESS);
        if (!entry) {
            break;
        }
        if (listing->terminators) {
            // Slots after the terminator are reported, but a caller is expected to stop at it.
            listing->afterTerminator++;
            continue;
        }
        switch (entry->kind) {
            case AFATFS_DIR_ENTRY_TERMINATOR:
                listing->terminators++;
                break;
            case AFATFS_DIR_ENTRY_VOLUME_LABEL:
                assert(entry->attrib & FAT_FILE_ATTRIBUTE_VOLUME_ID);
                listing->volumeLabels++;
                break;
            case AFATFS_DIR_ENTRY_FILE: {
                unsigned index = listing->files++;
                assert(index < 64 && strlen(entry->name) < 32 && entry->name[0]);
                strcpy(listing->names[index], entry->name);
                memcpy(listing->shortNames[index], entry->fileName, FAT_FILENAME_LENGTH);
                listing->sizes[index] = entry->fileSize;
                listing->clusters[index] = entry->firstCluster;
                listing->modified[index] = entry->modified;
                listing->attributes[index] = entry->attrib;
                if (entry->attrib & FAT_FILE_ATTRIBUTE_DIRECTORY) {
                    assert(entry->fileSize == 0);
                    listing->directories++;
                }
                break;
            }
            default:
                assert(entry->kind == AFATFS_DIR_ENTRY_EMPTY || entry->kind == AFATFS_DIR_ENTRY_OTHER);
                assert(!entry->name[0]);
                break;
        }
    }
    afatfs_findLast(directory);
}

static int findListed(const finderListing_t *listing, const char *name)
{
    for (unsigned index = 0; index < listing->files; index++) {
        if (!strcmp(listing->names[index], name)) {
            return (int)index;
        }
    }
    return -1;
}

// Every name readdir returns is listed once by the finder with the same fields, and nothing else is.
static void compareFinderWithReaddir(const finderListing_t *listing)
{
    afatfsRequest_t request;
    afatfsDirectory_t directory;
    afatfsFileInfo_t info;
    API_TEST(afatfs_opendir(&request, ".", &directory, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    unsigned count = 0;
    for (;;) {
        afatfsOperationStatus_e status = afatfs_readdir(&directory, &info);
        for (unsigned n = 0; status == AFATFS_OPERATION_IN_PROGRESS; n++) {
            assert(n < 200000);
            afatfs_poll();
            status = afatfs_readdir(&directory, &info);
        }
        assert(status == AFATFS_OPERATION_SUCCESS);
        if (!info.name[0]) {
            break;
        }
        int index = findListed(listing, info.name);
        assert(index == (int)count);
        assert(listing->clusters[index] == info.firstCluster && listing->sizes[index] == info.size);
        assert(listing->attributes[index] == info.attributes && listing->modified[index] == info.modified);
        count++;
    }
    assert(afatfs_closedir(&directory) == AFATFS_OPERATION_SUCCESS);
    assert(count == listing->files);
}

static void exerciseFinder(bool exfat)
{
    afatfsRequest_t request;
    afatfsFileInfo_t info;
#ifdef TEST_LFN
    const bool longNames = true;
#else
    const bool longNames = exfat;
#endif
    static finderListing_t first;
    static finderListing_t second;
    afatfsFilePtr_t file = openFile("ALPHA.TXT", "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"alpha", 5);
    closeFile(file);
    afatfsFilePtr_t handle = mkdirWait("BETA");
    assert(handle);
    closeFile(handle);
    if (longNames) {
        file = openFile("Gamma long name.bin", "w");
        assert(file);
        writeBytes(file, (const uint8_t *)"gamma!", 6);
        closeFile(file);
    }
    for (unsigned n = 0; n < 20; n++) {
        char name[16];
        sprintf(name, "F%02u.DAT", n);
        file = openFile(name, "w");
        assert(file);
        closeFile(file);
    }
    API_TEST(afatfs_unlink(&request, "F05.DAT", apiDone, &callbackContext), AFATFS_ERROR_NONE);

    afatfsFilePtr_t root = mkdirWait(".");
    assert(root);
    listWithFinder(root, &first);
    // A directory filled to its allocated end has no terminator; both filesystems then end with NULL.
    assert(first.terminators <= 1);
    int alpha = findListed(&first, "ALPHA.TXT");
    int beta = findListed(&first, "BETA");
    assert(alpha >= 0 && beta >= 0 && findListed(&first, "F05.DAT") < 0 && findListed(&first, "F19.DAT") >= 0);
    assert(!memcmp(first.shortNames[alpha], "ALPHA   TXT", FAT_FILENAME_LENGTH));
    assert(!memcmp(first.shortNames[beta], "BETA       ", FAT_FILENAME_LENGTH));
    assert(first.sizes[alpha] == 5 && !(first.attributes[alpha] & FAT_FILE_ATTRIBUTE_DIRECTORY));
    assert(first.sizes[beta] == 0 && (first.attributes[beta] & FAT_FILE_ATTRIBUTE_DIRECTORY));
    compareFinderWithReaddir(&first);
    // The finder agrees with stat on every field it shares.
    API_TEST(afatfs_stat(&request, "ALPHA.TXT", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(info.firstCluster == first.clusters[alpha] && info.modified == first.modified[alpha]);
    API_TEST(afatfs_stat(&request, "BETA", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(info.firstCluster == first.clusters[beta] && info.modified == first.modified[beta] && info.modified);
    if (longNames) {
        // FAT with LFN and exFAT both list the whole long name, once.
        int gamma = findListed(&first, "Gamma long name.bin");
        assert(gamma >= 0 && first.sizes[gamma] == 6);
        if (exfat) {
            // A name that does not fit 8.3 has no short form on exFAT.
            assert(!memcmp(first.shortNames[gamma], "           ", FAT_FILENAME_LENGTH));
        } else {
            // FAT keeps the generated alias.
            assert(!memcmp(first.shortNames[gamma], "GAMMAL~1BIN", FAT_FILENAME_LENGTH));
        }
    }
    // findFirst rewinds: a second pass sees the same entries in the same order.
    listWithFinder(root, &second);
    assert(first.files == second.files && first.afterTerminator == second.afterTerminator);
    for (unsigned index = 0; index < first.files; index++) {
        assert(!strcmp(first.names[index], second.names[index]) && first.clusters[index] == second.clusters[index]);
    }
    closeFile(root);

    // A subdirectory lists only its own entries: FAT skips "." and "..", which exFAT does not have.
    chdirTo("BETA");
    file = openFile("INNER.TXT", "w");
    assert(file);
    closeFile(file);
    handle = mkdirWait(".");
    assert(handle);
    listWithFinder(handle, &first);
    closeFile(handle);
    assert(first.terminators == 1 && first.files == 1 && !strcmp(first.names[0], "INNER.TXT"));
    compareFinderWithReaddir(&first);
    API_TEST(afatfs_unlink(&request, "INNER.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_chdir(NULL));

    // Clean up.
    API_TEST(afatfs_rmdir(&request, "BETA", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "ALPHA.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    if (longNames) {
        API_TEST(afatfs_unlink(&request, "Gamma long name.bin", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    }
    for (unsigned n = 0; n < 20; n++) {
        char name[16];
        sprintf(name, "F%02u.DAT", n);
        if (n != 5) {
            API_TEST(afatfs_unlink(&request, name, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        }
    }
    printf("finder (%s): kinds, names, fields, rewind and subdirectory listing passed\n", exfat ? "exFAT" : "FAT");
}

static afatfsOperationStatus_e chdirParentWait(void)
{
    static afatfsChdirParent_t state;
    afatfsOperationStatus_e status;
    for (unsigned n = 0; (status = afatfs_chdirParent(&state)) == AFATFS_OPERATION_IN_PROGRESS; n++) {
        assert(n < 2000000);
        pump();
    }
    return status;
}

static void expectCwd(const char *expected)
{
    afatfsRequest_t request;
    char path[256];
    API_TEST(afatfs_getcwd(&request, path, sizeof(path), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    if (strcmp(path, expected)) {
        fprintf(stderr, "cwd '%s', expected '%s'\n", path, expected);
    }
    assert(!strcmp(path, expected));
}

// afatfs_chdirParent climbs one level at a time on FAT (".." entries) and exFAT (search from the root).
static void exerciseChdirParent(bool exfat)
{
    afatfsRequest_t request;
    const char *names[] = {"PA", "PB", "PC"};
    for (unsigned n = 0; n < 3; n++) {
        afatfsFilePtr_t directory = mkdirWait(names[n]);
        assert(directory);
        // A sibling and a file at each level must not confuse the search.
        if (n == 1) {
            afatfsFilePtr_t sibling = mkdirWait("SIBLING");
            assert(sibling);
            closeFile(sibling);
        }
        assert(afatfs_chdir(directory));
        closeFile(directory);
    }
    expectCwd("/PA/PB/PC");
    assert(chdirParentWait() == AFATFS_OPERATION_SUCCESS);
    expectCwd("/PA/PB");
    // The parent is a working directory like any other: create, find and delete in it.
    afatfsFilePtr_t file = openFile("INPB.TXT", "w");
    assert(file);
    closeFile(file);
    API_TEST(afatfs_rmdir(&request, "PC", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "INPB.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(chdirParentWait() == AFATFS_OPERATION_SUCCESS);
    expectCwd("/PA");
    API_TEST(afatfs_rmdir(&request, "PB", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_rmdir(&request, "SIBLING", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(chdirParentWait() == AFATFS_OPERATION_SUCCESS);
    expectCwd("/");
    // At the root it stays at the root.
    assert(chdirParentWait() == AFATFS_OPERATION_SUCCESS);
    expectCwd("/");
    API_TEST(afatfs_rmdir(&request, "PA", apiDone, &callbackContext), AFATFS_ERROR_NONE);

    // exFAT searches at most AFATFS_CHDIR_PARENT_DEPTH levels; FAT follows ".." at any depth.
    char name[8];
    for (unsigned n = 0; n < AFATFS_CHDIR_PARENT_DEPTH + 2; n++) {
        sprintf(name, "D%u", n);
        afatfsFilePtr_t directory = mkdirWait(name);
        assert(directory);
        assert(afatfs_chdir(directory));
        closeFile(directory);
    }
    if (exfat) {
        assert(chdirParentWait() == AFATFS_OPERATION_FAILURE && afatfs_getLastError() == AFATFS_ERROR_UNSUPPORTED);
        assert(afatfs_chdir(NULL));
    } else {
        for (unsigned n = AFATFS_CHDIR_PARENT_DEPTH + 2; n > 0; n--) {
            assert(chdirParentWait() == AFATFS_OPERATION_SUCCESS);
        }
        expectCwd("/");
    }
    for (unsigned depth = AFATFS_CHDIR_PARENT_DEPTH + 2; depth > 0; depth--) {
        // Walk down to the deepest remaining directory's parent and remove that directory.
        for (unsigned n = 0; n + 1 < depth; n++) {
            sprintf(name, "D%u", n);
            afatfsFilePtr_t directory = mkdirWait(name);
            assert(directory);
            assert(afatfs_chdir(directory));
            closeFile(directory);
        }
        sprintf(name, "D%u", depth - 1);
        API_TEST(afatfs_rmdir(&request, name, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(afatfs_chdir(NULL));
    }
    printf("chdirParent (%s): nested climb, use of the parent, root and depth limit passed\n", exfat ? "exFAT" : "FAT");
}

// Behaviour that used to differ between FAT and exFAT: label case, case-only rename and directory allocation.
static void exerciseApiParity(bool exfat)
{
    afatfsRequest_t request;
    afatfsFileInfo_t info;
    afatfsVolumeInfo_t volume;
    API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    char saved[FAT_VOLUME_LABEL_BUFFER_SIZE];
    strcpy(saved, volume.label);
    API_TEST(afatfs_setlabel(&request, "lower Lab1", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(volume.label, "LOWER LAB1"));
    API_TEST(afatfs_setlabel(&request, saved, apiDone, &callbackContext), AFATFS_ERROR_NONE);

    // A rename that only changes case keeps the data and the object; a real conflict still reports EXISTS.
    afatfsFilePtr_t file = openFile("casefile.txt", "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"case", 4);
    closeFile(file);
    file = openFile("OTHER.TXT", "w");
    assert(file);
    closeFile(file);
    API_TEST(afatfs_stat(&request, "casefile.txt", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    uint32_t cluster = info.firstCluster;
#ifdef TEST_LFN
    const bool caseNames = true;
#else
    const bool caseNames = exfat;
#endif
    const char *upper = "CaseFile.TXT";
    if (caseNames) {
        API_TEST(afatfs_rename(&request, "casefile.txt", upper, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        API_TEST(afatfs_stat(&request, "CASEFILE.TXT", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(!strcmp(info.name, upper) && info.size == 4 && info.firstCluster == cluster);
    } else {
        // Without long names a FAT name is a single 8.3 spelling, so the new spelling is the same object.
        API_TEST(afatfs_rename(&request, "casefile.txt", upper, apiDone, &callbackContext), AFATFS_ERROR_EXISTS);
        upper = "CASEFILE.TXT";
    }
    API_TEST(afatfs_rename(&request, upper, "other.txt", apiDone, &callbackContext), AFATFS_ERROR_EXISTS);
    API_TEST(afatfs_unlink(&request, upper, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_unlink(&request, "OTHER.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    API_TEST(afatfs_stat(&request, "casefile.txt", &info, apiDone, &callbackContext), AFATFS_ERROR_NOT_FOUND);

    // afatfs_fGetFileInfo describes an open object the same way on both filesystems.
    const char *infoName = caseNames ? "Info file name.dat" : "INFO.DAT";
    file = openFile(infoName, "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"0123456789", 10);
    afatfsDirEntry_t described;
    fileInfoWait(file, &described);
    closeFile(file);
    API_TEST(afatfs_stat(&request, infoName, &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(described.name, infoName) && described.fileSize == 10 && described.validSize <= 10);
    assert(described.firstCluster == info.firstCluster && described.attrib == info.attributes);
    assert(!memcmp(described.fileName, caseNames ? (exfat ? "           " : "INFOFI~1DAT") : "INFO    DAT", 11));
    file = openFile(infoName, "r");
    assert(file);
    fileInfoWait(file, &described);
    closeFile(file);
    assert(described.validSize == 10 && described.modified == info.modified && described.created == info.created);
    API_TEST(afatfs_unlink(&request, infoName, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    afatfsFilePtr_t root = mkdirWait(".");
    assert(root);
    fileInfoWait(root, &described);
    closeFile(root);
    assert(!strcmp(described.name, "/") && (described.attrib & FAT_FILE_ATTRIBUTE_DIRECTORY) && !described.fileSize);

    // Directories report no size and no allocation through stat, fstat and readdir.
    afatfsFilePtr_t directory = mkdirWait("ALLOCDIR");
    assert(directory);
    while (afatfs_fstat(directory, &info) == AFATFS_OPERATION_IN_PROGRESS) {
        pump();
    }
    assert(info.size == 0 && info.allocatedSize == 0);
    fileInfoWait(directory, &described);
    assert(!strcmp(described.name, "ALLOCDIR") && described.fileSize == 0);
    assert(described.firstCluster == info.firstCluster);
    closeFile(directory);
    API_TEST(afatfs_stat(&request, "ALLOCDIR", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(info.size == 0 && info.allocatedSize == 0 && (info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY));
    afatfsDirectory_t listing;
    API_TEST(afatfs_findfirst(&request, &listing, &info, ".", "ALLOCDIR", apiDone, &callbackContext),
        AFATFS_ERROR_NONE);
    assert(!strcmp(info.name, "ALLOCDIR") && info.allocatedSize == 0);
    assert(afatfs_closedir(&listing) == AFATFS_OPERATION_SUCCESS);
    API_TEST(afatfs_rmdir(&request, "ALLOCDIR", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    printf("API parity (%s): label case, case-only rename, fGetFileInfo, directory allocation passed\n",
        exfat ? "exFAT" : "FAT");
}

#ifndef TEST_FAT_ONLY
// Write an exFAT file entry set for an ASCII name; returns the number of 32-byte entries written.
static unsigned writeExfatSet(
    uint8_t *set, const char *name, uint16_t attributes, uint32_t firstCluster, uint32_t size, uint8_t flags)
{
    unsigned length = (unsigned)strlen(name);
    unsigned count = 2 + (length + 14) / 15;
    memset(set, 0, count * 32);
    exFatFileEntry_t *primary = (exFatFileEntry_t *)set;
    exFatStreamEntry_t *stream = (exFatStreamEntry_t *)(set + 32);
    primary->type = EXFAT_DIR_FILEDIR;
    primary->numOfEntries = (uint8_t)(count - 1);
    primary->fileAttirb = attributes;
    primary->creationDate = primary->lastWriteDate = 0x5A21;
    stream->type = EXFAT_DIR_STREAM;
    stream->flags = flags;
    stream->nameLength = (uint8_t)length;
    stream->nameHash = nameHash(name);
    stream->firstCluster = firstCluster;
    stream->fileSize = size;
    stream->dataSize = size;
    for (unsigned n = 0; n < length; n++) {
        uint8_t *unit = set + 64 + n / 15 * 32;
        unit[0] = EXFAT_DIR_FILENAME;
        unit[2 + n % 15 * 2] = (uint8_t)name[n];
    }
    primary->checksum = checksum(set, count * 32);
    return count;
}

// Directories written by other drivers can be NoFatChain: listing, rewind and lookups must follow them too.
static void exerciseFinderNoFatChain(void)
{
    format(false);
    // Root cluster 5: bitmap, up-case, existing.bin (entries 0..4), then the new directory and a terminator.
    uint8_t *root = cluster(5);
    unsigned used = writeExfatSet(root + 5 * 32, "nofat dir", FAT_FILE_ATTRIBUTE_DIRECTORY, 600, 2 * SECTOR, 3);
    memset(root + (5 + used) * 32, 0, (16 - 5 - used) * 32);
    occupied(600);
    occupied(601);
    unsigned offset = 0;
    for (unsigned n = 0; n < 6; n++) {
        char name[16];
        sprintf(name, "child %u.txt", n);
        // The FAT is deliberately left empty for clusters 600 and 601.
        offset += writeExfatSet(cluster(600) + offset * 32, name, FAT_FILE_ATTRIBUTE_ARCHIVE, 0, 0, 1);
    }
    assert(offset > 16); // The last sets live in the second, non-chained cluster.
    bootChecksum();
    memcpy(media + PARTITION * SECTOR + 12 * SECTOR, media + PARTITION * SECTOR, 12 * SECTOR);
    mount();
    static finderListing_t listing;
    afatfsFilePtr_t root0 = mkdirWait(".");
    assert(root0);
    listWithFinder(root0, &listing);
    closeFile(root0);
    int index = findListed(&listing, "nofat dir");
    assert(index >= 0 && listing.clusters[index] == 600 && listing.sizes[index] == 0);
    afatfsFilePtr_t directory = mkdirWait("nofat dir");
    assert(directory);
    listWithFinder(directory, &listing);
    assert(listing.files == 6 && listing.terminators == 1);
    for (unsigned n = 0; n < 6; n++) {
        char name[16];
        sprintf(name, "child %u.txt", n);
        assert(findListed(&listing, name) == (int)n);
    }
    assert(afatfs_chdir(directory));
    closeFile(directory);
    afatfsFilePtr_t file = openFile("CHILD 5.TXT", "r");
    assert(file);
    closeFile(file);
    assert(afatfs_chdir(NULL));
    unmount();
    puts("finder: NoFatChain directory listing, rewind and lookup across clusters passed");
}
#endif

// On a full volume mkdir reports NULL with AFATFS_ERROR_NO_SPACE and keeps no handle open.
static void exerciseMkdirFull(void)
{
    afatfsFilePtr_t handles[AFATFS_MAX_OPEN_FILES];
    for (unsigned n = 0; n <= AFATFS_MAX_OPEN_FILES; n++) {
        char name[16];
        sprintf(name, "FULL%u", n);
        assert(!mkdirWait(name));
        assert(afatfs_getLastError() == AFATFS_ERROR_NO_SPACE);
    }
    for (unsigned n = 0; n < AFATFS_MAX_OPEN_FILES; n++) {
        handles[n] = mkdirWait(".");
        assert(handles[n]);
    }
    for (unsigned n = 0; n < AFATFS_MAX_OPEN_FILES; n++) {
        closeFile(handles[n]);
    }
    puts("mkdir on a full volume: NULL callback, no-space error and no leaked handle passed");
}

typedef struct pendingMkdir_t {
    afatfsFilePtr_t file;
    bool called;
} pendingMkdir_t;
static void pendingDone(afatfsFilePtr_t file, void *user)
{
    pendingMkdir_t *pending = (pendingMkdir_t *)user;
    assert(!pending->called); // Exactly one callback per accepted or rejected request.
    pending->file = file;
    pending->called = true;
}

static void exerciseMkdir(bool exfat, uint32_t start)
{
    afatfsRequest_t request;
    afatfsFileInfo_t info;
    char path[128];
    unsigned directories;
    uint32_t freeBefore = freeClusters();

    // New directory: the handle is returned, it is a directory with one cluster and FAT-like metadata.
    afatfsFilePtr_t handle = mkdirWait("MKDIR1");
    assert(handle);
    assert(afatfs_getFileFreeBufferSpace(handle) == 0);
    fstatWait(handle, &info);
    assert((info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY) && info.size == 0 && info.firstCluster >= 2);
    assert(info.created && info.modified == info.created);
    const uint32_t firstCluster = info.firstCluster;
    closeFile(handle);
    // One cluster for the directory, plus one if its parent had to grow.
    uint32_t freeAfter = freeClusters();
    assert(freeAfter < freeBefore && freeBefore - freeAfter <= 2);
    API_TEST(afatfs_stat(&request, "MKDIR1", &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert((info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY) && info.size == 0 && info.firstCluster == firstCluster);
    assert(info.created && info.modified == info.created);
    assert(listDirectory("MKDIR1", &directories) == 0);

    // Existing directory: opened again (also twice at once, and case-insensitively), nothing allocated.
    handle = mkdirWait("MKDIR1");
    assert(handle);
    afatfsFilePtr_t again = mkdirWait("mkdir1");
    assert(again && again != handle);
    fstatWait(again, &info);
    assert(info.firstCluster == firstCluster);
    closeFile(again);
    closeFile(handle);
    assert(freeClusters() == freeAfter);

    // Existing file, invalid names and a second pending create: the callback reports NULL, nothing is created.
    afatfsFilePtr_t file = openFile("PLAIN.TXT", "w");
    assert(file);
    closeFile(file);
    assert(!mkdirWait("PLAIN.TXT") && afatfs_getLastError() == AFATFS_ERROR_EXISTS);
    assert(!mkdirWait("bad/name") && afatfs_getLastError() == AFATFS_ERROR_INVALID_NAME);
    assert(!mkdirWait("..") && afatfs_getLastError() == AFATFS_ERROR_INVALID_NAME);
    assert(!mkdirWait("TRAIL.") && afatfs_getLastError() == AFATFS_ERROR_INVALID_NAME);
    API_TEST(afatfs_stat(&request, "TRAIL", &info, apiDone, &callbackContext), AFATFS_ERROR_NOT_FOUND);
    pendingMkdir_t first = {NULL, false};
    pendingMkdir_t second = {NULL, false};
    assert(afatfs_mkdir("PENDING", pendingDone, &first));
    const bool accepted = afatfs_mkdir("PENDING2", pendingDone, &second);
    // A rejected request reports NULL synchronously; an accepted one completes later.
    assert(accepted || (second.called && !second.file));
    for (unsigned n = 0; !first.called || !second.called; n++) {
        assert(n < 200000);
        pump();
    }
    assert(first.file && (!accepted || second.file));
    closeFile(first.file);
    API_TEST(afatfs_rmdir(&request, "PENDING", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    if (accepted) {
        closeFile(second.file);
        API_TEST(afatfs_rmdir(&request, "PENDING2", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    }

    // "." opens the working directory, at the root and below it.
    handle = mkdirWait(".");
    assert(handle);
    fstatWait(handle, &info);
    assert(info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY);
    closeFile(handle);

    // Nested directories, working directory changes, files inside and getcwd.
    chdirTo("MKDIR1");
    handle = mkdirWait("NESTED");
    assert(handle);
    fstatWait(handle, &info);
    const uint32_t nestedCluster = info.firstCluster;
    assert(nestedCluster != firstCluster);
    assert(afatfs_chdir(handle));
    closeFile(handle);
    handle = mkdirWait(".");
    assert(handle);
    fstatWait(handle, &info);
    assert(info.firstCluster == nestedCluster);
    closeFile(handle);
    file = openFile("DATA.TXT", "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"nested", 6);
    closeFile(file);
    API_TEST(afatfs_getcwd(&request, path, sizeof(path), apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(!strcmp(path, "/MKDIR1/NESTED"));
    assert(afatfs_chdir(NULL));
    assert(listDirectory("MKDIR1", &directories) == 1 && directories == 1);

    handle = mkdirWait("EMPTYDIR");
    assert(handle);
    closeFile(handle);

    // Everything survives a remount.
    unmount();
#ifndef TEST_FAT_ONLY
    if (exfat) {
        checkExfatDirectory(start, "MKDIR1", false);
        checkExfatDirectory(start, "EMPTYDIR", true);
    }
#else
    (void)start;
#endif
    mount();
    assert(listDirectory("EMPTYDIR", &directories) == 0);
    API_TEST(afatfs_rmdir(&request, "EMPTYDIR", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    chdirTo("MKDIR1");
    chdirTo("NESTED");
    file = openFile("DATA.TXT", "r");
    assert(file);
    uint8_t buffer[6];
    readBytes(file, buffer, sizeof(buffer));
    assert(!memcmp(buffer, "nested", sizeof(buffer)));
    closeFile(file);
    API_TEST(afatfs_unlink(&request, "DATA.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_chdir(NULL));

    // Removal: non-empty is refused, empty directories release their clusters.
    API_TEST(afatfs_rmdir(&request, "MKDIR1", apiDone, &callbackContext), AFATFS_ERROR_NOT_EMPTY);
    chdirTo("MKDIR1");
    API_TEST(afatfs_rmdir(&request, "NESTED", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(afatfs_chdir(NULL));
    freeBefore = freeClusters();
    API_TEST(afatfs_rmdir(&request, "MKDIR1", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    assert(freeClusters() == freeBefore + 1);
    API_TEST(afatfs_stat(&request, "MKDIR1", &info, apiDone, &callbackContext), AFATFS_ERROR_NOT_FOUND);
    API_TEST(afatfs_unlink(&request, "PLAIN.TXT", apiDone, &callbackContext), AFATFS_ERROR_NONE);

    // Enough directories to grow the parent directory.
    for (unsigned n = 0; n < 24; n++) {
        char name[16];
        sprintf(name, "D%u", n);
        handle = mkdirWait(name);
        assert(handle);
        closeFile(handle);
    }
    unmount();
    mount();
    for (unsigned n = 0; n < 24; n++) {
        char name[16];
        sprintf(name, "D%u", n);
        API_TEST(afatfs_stat(&request, name, &info, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(info.attributes & FAT_FILE_ATTRIBUTE_DIRECTORY);
        API_TEST(afatfs_rmdir(&request, name, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    }

    // Long names (exFAT, or FAT with LFN): case-insensitive lookup and growth of the new directory.
#ifdef TEST_LFN
    const bool longNames = true;
#else
    const bool longNames = exfat;
#endif
    if (longNames) {
        const char *longName = "My Long Directory Name 2026";
        handle = mkdirWait(longName);
        assert(handle);
        closeFile(handle);
        chdirTo("MY LONG DIRECTORY NAME 2026");
        for (unsigned n = 0; n < 40; n++) {
            char name[32];
            sprintf(name, "entry file %02u.txt", n);
            file = openFile(name, "w");
            assert(file);
            closeFile(file);
        }
        handle = mkdirWait("deep sub directory");
        assert(handle);
        closeFile(handle);
        assert(afatfs_chdir(NULL));
        unmount();
#ifndef TEST_FAT_ONLY
        if (exfat) {
            const exfatLayout_t layout = exfatLayout(start);
            const uint32_t rootBytes = exfatReadRoot(&layout);
            const exFatStreamEntry_t *stream = (const exFatStreamEntry_t *)(exfatFindSet(rootBytes, longName) + 32);
            // The grown directory publishes its full allocation as both data length and valid data length.
            assert(stream->dataSize > layout.sectorsPerCluster * SECTOR || layout.sectorsPerCluster > 8);
            assert(stream->fileSize == stream->dataSize && stream->dataSize % (layout.sectorsPerCluster * SECTOR) == 0);
        }
#endif
        mount();
        assert(listDirectory("my long directory name 2026", &directories) == 41 && directories == 1);
        chdirTo(longName);
        for (unsigned n = 0; n < 40; n++) {
            char name[32];
            sprintf(name, "entry file %02u.txt", n);
            API_TEST(afatfs_unlink(&request, name, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        }
        freeBefore = freeClusters();
        API_TEST(afatfs_rmdir(&request, "deep sub directory", apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(freeClusters() == freeBefore + 1);
        assert(afatfs_chdir(NULL));
        // The grown directory releases all of its clusters.
        API_TEST(afatfs_rmdir(&request, longName, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(freeClusters() > freeBefore + 2);
    }
    printf("mkdir (%s): create, reopen, errors, nested, cwd, readdir, remount, rmdir%s passed\n",
        exfat ? "exFAT" : "FAT", longNames ? ", long names" : "");
}

#endif

static void exerciseAccessProtection(bool exfat)
{
    uint8_t data[700];
    memset(data, 0x39, sizeof(data));
    afatfsFilePtr_t file = openFile("GUARD.BIN", "w");
    assert(file);
    writeBytes(file, data, sizeof(data));
    closeFile(file);

    file = openFile("guard.bin", "r");
    assert(file);
    unsigned before = submittedWrites;
    completed = false;
    assert(!afatfs_ftruncate(file, fileDone, &callbackContext));
    assert(!afatfs_funlink(file, done, &callbackContext));
    assert(afatfs_fwrite(file, data, 1) == 0);
    afatfs_fputc(file, 0xFF);
    uint32_t size;
    uint32_t position;
    assert(!completed && submittedWrites == before);
    assert(afatfs_fGetSize(file, &size) && size == sizeof(data));
    assert(afatfs_ftell(file, &position) && position == 0);
    afatfsFilePtr_t reader = openFile("GUARD.BIN", "r");
    assert(reader && reader != file);
    assert(!openFile("GUARD.BIN", "r+"));
    closeFile(reader);
    assert(!openFile("GUARD.BIN", "w"));
    closeFile(file);

    const char *modes[] = {"r+", "w+", "a", "a+", "as"};
    for (unsigned n = 0; n < sizeof(modes) / sizeof(modes[0]); n++) {
        file = openFile("GUARD.BIN", modes[n]);
        assert(file);
        assert(!openFile("guard.bin", "r"));
        assert(!openFile("guard.bin", "r+"));
        assert(!openFile("guard.bin", "w"));
        assert(!openFile("guard.bin", "a"));
        closeFile(file);
    }

    // Queue both requests before servicing delayed I/O, for existing and newly created files.
    const char *names[] = {"GUARD.BIN", "PENDING.BIN"};
    for (unsigned n = 0; n < 2; n++) {
        pendingOpen_t a = {0};
        pendingOpen_t b = {0};
        holdIO = true;
        assert(afatfs_fopen(names[n], "a", concurrentOpen, &a));
        assert(afatfs_fopen(names[n], "a", concurrentOpen, &b));
        holdIO = false;
        for (unsigned p = 0; !a.done || !b.done; p++) {
            assert(p < 200000);
            pump();
        }
        assert((a.file != NULL) != (b.file != NULL));
        closeFile(a.file ? a.file : b.file);
    }
    // The same name in a different directory is a different file.
    completed = false;
    assert(afatfs_mkdir("GUARDDIR", fileDone, &callbackContext));
    waitDone();
    afatfsFilePtr_t directory = opened;
    assert(directory && afatfs_chdir(directory));
    closeFile(directory);
    file = openFile("GUARD.BIN", "w");
    assert(file);
    assert(afatfs_chdir(NULL));
    reader = openFile("GUARD.BIN", "r");
    assert(reader);
    closeFile(reader);
    closeFile(file);
    unmount();

    // Set the on-disk attribute externally, then mount with an empty cache.
    uint8_t *guard = NULL;
    for (unsigned offset = 0; offset + 96 <= sizeof(media); offset += 32) {
        uint8_t *entry = media + offset;
        if (exfat && (entry < cluster(5) || entry >= cluster(5) + SECTOR)) {
            continue;
        }
        if (!exfat && !memcmp(entry, "GUARD   BIN", 11)) {
            guard = entry;
            break;
        }
        if (exfat && entry[0] == EXFAT_DIR_FILEDIR && entry[1] == 2 && entry[32] == EXFAT_DIR_STREAM &&
            entry[35] == 9 && entry[64] == EXFAT_DIR_FILENAME) {
            bool match = true;
            for (unsigned j = 0; j < 9; j++) {
                if (entry[66 + j * 2] != (uint8_t)"GUARD.BIN"[j] || entry[67 + j * 2]) {
                    match = false;
                }
            }
            if (match) {
                guard = entry;
                break;
            }
        }
    }
    assert(guard);
    if (exfat) {
        ((exFatFileEntry_t *)guard)->fileAttirb |= FAT_FILE_ATTRIBUTE_READ_ONLY;
        ((exFatFileEntry_t *)guard)->checksum = checksum(guard, 96);
    } else {
        ((fatDirectoryEntry_t *)guard)->attrib |= FAT_FILE_ATTRIBUTE_READ_ONLY;
    }
    mount();
    const char *denied[] = {"r+", "w", "w+", "a", "a+", "as", "ws"};
    before = submittedWrites;
    for (unsigned n = 0; n < sizeof(denied) / sizeof(denied[0]); n++) {
        assert(!openFile("GUARD.BIN", denied[n]));
    }
    assert(submittedWrites == before);
    file = openFile("GUARD.BIN", "r");
    assert(file);
    assert(!afatfs_ftruncate(file, NULL, NULL) && !afatfs_funlink(file, NULL, NULL));
    assert(afatfs_fGetSize(file, &size) && size == sizeof(data));
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x39);
    }
    closeFile(file);
    printf("access protection (%s): read-only mode/attribute, shared readers and exclusive writers passed\n",
        exfat ? "exFAT" : "FAT");
}

static void closeConflictOpened(afatfsFilePtr_t file, void *user)
{
    // A cold directory may require I/O before checking identity. A successful
    // reopen is only allowed after the original close callback has completed.
    assert(!file || completed);
    concurrentOpen(file, user);
}

static void exerciseCloseDurability(void)
{
    const backendFailure_e failures[] = {FAIL_NONE, FAIL_WRITE_SUBMIT, FAIL_WRITE_CALLBACK, FAIL_END_WRITE};
    for (unsigned f = 0; f < sizeof(failures) / sizeof(failures[0]); f++) {
        afatfsFilePtr_t file = openFile("CLOSE.BIN", "w");
        assert(file);
        uint8_t data[777];
        memset(data, 0xD3, sizeof(data));
        writeBytes(file, data, sizeof(data));
        dirtyLastByte(file, sizeof(data) - 1, data[sizeof(data) - 1]);
        backendFailure.kind = failures[f];
        backendFailure.target = failures[f] == FAIL_END_WRITE ? TARGET_STOP : TARGET_DATA;
        backendFailure.hits = 0;
        holdIO = true;
        completed = false;
        assert(afatfs_fclose(file, done, &callbackContext));
        pendingOpen_t conflict = {0};
        assert(afatfs_fopen("CLOSE.BIN", "r+", closeConflictOpened, &conflict));
        for (unsigned p = 0; p < 32; p++) {
            pump();
            assert(!completed && !afatfs_canPowerOff());
        }
        assert(!conflict.file);
        holdIO = false;
        if (failures[f] != FAIL_NONE) {
            for (unsigned p = 0; backendFailure.hits < 3; p++) {
                assert(p < 200000);
                pump();
                assert(!completed && !afatfs_canPowerOff());
            }
            for (unsigned p = 0; p < 32; p++) {
                pump();
                assert(!completed);
            }
        }
        backendFailure.kind = FAIL_NONE;
        waitDone();
        assert(!io.pending && !afatfs_canPowerOff());
        // Drop all RAM state immediately after the close callback, without destroy/flush.
        afatfs_notifyMediaRemoved();
        mount();
        file = openFile("CLOSE.BIN", "r");
        assert(file);
        uint32_t size;
        assert(afatfs_fGetSize(file, &size) && size == sizeof(data));
        memset(data, 0, sizeof(data));
        readBytes(file, data, sizeof(data));
        for (unsigned n = 0; n < sizeof(data); n++) {
            assert(data[n] == 0xD3);
        }
        closeFile(file);
    }
    puts("close durability: held I/O, failed submission/ACK/end-write and immediate remount passed");
}

#ifdef TEST_LFN
#include "fat_lfn.inc"
#endif

#ifndef AFATFS_USE_FREEFILE
// FAT32 with 4-sector clusters: the only FAT32 layout where AFATFS_PREALLOC_CLUSTERS links runs.
// The volume is larger than the simulated media; the tests only touch its first clusters.
enum {
    PRE_SPC = 4,
    PRE_CLUSTERS = 65530,
    PRE_FAT_SECTORS = ((PRE_CLUSTERS + 2) * 4 + 511) / 512,
    PRE_HEAP = PARTITION + 1 + PRE_FAT_SECTORS * 2,
    PRE_CLUSTER_BYTES = PRE_SPC * SECTOR,
    PRE_SCAN = 4000,
    PRE_IMAGE_SECTORS = PRE_HEAP + PRE_SCAN * PRE_SPC
};

static uint8_t preImage[PRE_IMAGE_SECTORS * SECTOR];

static uint32_t preFat(unsigned copy, uint32_t cluster)
{
    return get32(media + (PARTITION + 1 + copy * PRE_FAT_SECTORS) * SECTOR + cluster * 4) & 0x0FFFFFFFU;
}

static void preFormat(void)
{
    memset(media, 0, PRE_IMAGE_SECTORS * SECTOR);
    memset(&io, 0, sizeof(io));
    cardPresent = true;
    mbrPartitionEntry_t *part = (mbrPartitionEntry_t *)(media + 446);
    part->type = MBR_PARTITION_TYPE_FAT32;
    part->lbaBegin = PARTITION;
    part->numSectors = PRE_HEAP - PARTITION + PRE_CLUSTERS * PRE_SPC;
    media[510] = 0x55;
    media[511] = 0xAA;
    uint8_t *boot = media + PARTITION * SECTOR;
    fatVolumeID_t *volume = (fatVolumeID_t *)boot;
    volume->jmpBoot[0] = 0xEB;
    volume->jmpBoot[1] = 0x3C;
    volume->jmpBoot[2] = 0x90;
    volume->fat.bytesPerSector = SECTOR;
    volume->fat.sectorsPerCluster = PRE_SPC;
    volume->fat.reservedSectorCount = 1;
    volume->fat.numFATs = 2;
    volume->fat.totalSectors32 = part->numSectors;
    volume->fat.fatDescriptor.fat32.FATSize32 = PRE_FAT_SECTORS;
    volume->fat.fatDescriptor.fat32.rootCluster = 2;
    boot[510] = 0x55;
    boot[511] = 0xAA;
    for (unsigned copy = 0; copy < 2; copy++) {
        uint8_t *table = media + (PARTITION + 1 + copy * PRE_FAT_SECTORS) * SECTOR;
        put32(table, 0x0FFFFFF8);
        put32(table + 4, 0x0FFFFFFF);
        put32(table + 8, 0x0FFFFFFF);
    }
}

static const fatDirectoryEntry_t *preEntry(const char *shortName)
{
    const fatDirectoryEntry_t *entry = (const fatDirectoryEntry_t *)(media + PRE_HEAP * SECTOR);
    for (unsigned index = 0; index < PRE_CLUSTER_BYTES / sizeof(*entry); index++) {
        if (memcmp(entry[index].fileName, shortName, 11) == 0) {
            return &entry[index];
        }
    }
    return NULL;
}

static unsigned preChain(const fatDirectoryEntry_t *entry)
{
    uint32_t cluster = (uint32_t)entry->firstClusterHigh << 16 | entry->firstClusterLow;
    unsigned count = 0;
    while (cluster) {
        assert(cluster >= 3 && cluster < PRE_SCAN && ++count < PRE_SCAN);
        uint32_t next = preFat(0, cluster);
        assert(next);
        cluster = next >= 0x0FFFFFF8U ? 0 : next;
    }
    return count;
}

static const fatDirectoryEntry_t *preEntry(const char *shortName);

// Clusters in use below PRE_SCAN, leaving out the contiguous freefile of AFATFS_USE_FREEFILE builds.
static unsigned preOccupied(void)
{
    uint32_t skipFirst = 0;
    uint32_t skipEnd = 0;
    const fatDirectoryEntry_t *freeFile = preEntry("FREESPACE  ");
    if (freeFile) {
        skipFirst = (uint32_t)freeFile->firstClusterHigh << 16 | freeFile->firstClusterLow;
        skipEnd = skipFirst + (freeFile->fileSize + PRE_CLUSTER_BYTES - 1) / PRE_CLUSTER_BYTES;
    }
    unsigned total = 0;
    for (uint32_t cluster = 2; cluster < PRE_SCAN; cluster++) {
        total += preFat(0, cluster) != 0 && (cluster < skipFirst || cluster >= skipEnd);
    }
    return total;
}

// Root cluster plus the chains of every short entry in it (the FAT journal file included, when enabled).
static unsigned preRootClusters(void)
{
    const fatDirectoryEntry_t *entry = (const fatDirectoryEntry_t *)(media + PRE_HEAP * SECTOR);
    unsigned total = 1;
    for (unsigned index = 0; index < PRE_CLUSTER_BYTES / sizeof(*entry) && entry[index].fileName[0]; index++) {
        if ((uint8_t)entry[index].fileName[0] != 0xE5 && (entry[index].attrib & 0x0F) != 0x0F &&
            !(entry[index].attrib & 0x08) && memcmp(entry[index].fileName, "FREESPACE  ", 11) != 0) {
            total += preChain(&entry[index]);
        }
    }
    return total;
}

static unsigned preNeeded(uint32_t size)
{
    return (size + PRE_CLUSTER_BYTES - 1) / PRE_CLUSTER_BYTES;
}

static uint8_t prePattern(uint32_t index, uint8_t seed)
{
    return (uint8_t)(index * 7U + index / 251U + seed);
}

static void preFill(uint8_t *buffer, uint32_t offset, unsigned count, uint8_t seed)
{
    for (unsigned index = 0; index < count; index++) {
        buffer[index] = prePattern(offset + index, seed);
    }
}

// After clean closes: both FATs match, every listed file's chain is exactly its size and nothing else is allocated.
static void preAudit(const char *const *names, unsigned nameCount)
{
    assert(memcmp(media + (PARTITION + 1) * SECTOR, media + (PARTITION + 1 + PRE_FAT_SECTORS) * SECTOR,
               PRE_FAT_SECTORS * SECTOR) == 0);
    for (unsigned index = 0; index < nameCount; index++) {
        const fatDirectoryEntry_t *entry = preEntry(names[index]);
        assert(entry);
        assert(preChain(entry) == preNeeded(entry->fileSize));
    }
    assert(preOccupied() == preRootClusters());
}

// A read that ends on a sector boundary can leave the next-sector seek queued; close is accepted once it ends.
static void preClose(afatfsFilePtr_t file)
{
    uint32_t position;
    for (unsigned n = 0; !afatfs_ftell(file, &position); n++) {
        assert(n < 200000);
        pump();
    }
    closeFile(file);
}

static void preCheckFile(const char *name, uint32_t size, uint8_t seed)
{
    static uint8_t check[160 * 1024];
    assert(size <= sizeof(check));
    afatfsFilePtr_t file = openFile(name, "r");
    assert(file);
    uint32_t actual;
    assert(afatfs_fGetSize(file, &actual) && actual == size);
    readBytes(file, check, size);
    for (uint32_t index = 0; index < size; index++) {
        assert(check[index] == prePattern(index, seed));
    }
    preClose(file);
}

static void preWriteRecords(afatfsFilePtr_t file, uint32_t offset, uint32_t count, uint8_t seed)
{
    uint8_t record[32];
    for (uint32_t done = 0; done < count;) {
        unsigned length = count - done < sizeof(record) ? count - done : sizeof(record);
        preFill(record, offset + done, length, seed);
        writeBytes(file, record, length);
        done += length;
    }
}

static unsigned preLoggerCut(unsigned cutAfter, uint32_t *written)
{
    memcpy(media, preImage, sizeof(preImage));
    memset(&io, 0, sizeof(io));
    cardPresent = true;
    mount();
    unsigned start = writes;
    afatfsFilePtr_t file = openFile("CUT.BIN", "w");
    assert(file);
    uint8_t record[32];
    *written = 0;
    for (unsigned n = 0; *written < 40 * PRE_CLUSTER_BYTES; n++) {
        assert(n < 2000000);
        if (writes - start >= cutAfter) {
            cardPresent = false;
            afatfs_notifyMediaRemoved();
            return writes - start;
        }
        if (afatfs_getFreeBufferSpace() >= sizeof(record)) {
            preFill(record, *written, sizeof(record), 9);
            *written += afatfs_fwrite(file, record, sizeof(record));
        }
        afatfs_poll();
        assert(afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL);
    }
    preClose(file);
    unmount();
    return writes - start;
}

static void exerciseFatPrealloc(void)
{
    static uint8_t buffer[8192];
    preFormat();
    mount();

    // 1. Small-record logger: one FAT write per copy per run instead of per cluster.
    unsigned fatStart = writes;
    countFirst = PARTITION + 1;
    countEnd = PRE_HEAP;
    countedWrites = 0;
    afatfsFilePtr_t file = openFile("LOG.BIN", "w");
    assert(file);
    const uint32_t logSize = 37 * PRE_CLUSTER_BYTES + 100;
    preWriteRecords(file, 0, logSize, 1);
    preClose(file);
    unsigned fatWrites = countedWrites;
    countEnd = 0;
    printf("FAT32 4-sector clusters, 37-cluster logger: %u FAT writes, %u writes in all\n", fatWrites,
        writes - fatStart);
#if AFATFS_PREALLOC_CLUSTERS >= 16
    // 3 runs plus the close trim, in both copies; the original path writes both copies for every cluster.
    assert(fatWrites <= 16);
#endif
    unmount();
    mount();
    preCheckFile("LOG.BIN", logSize, 1);
    const char *names1[] = {"LOG     BIN"};
    unmount();
    preAudit(names1, 1);

    // 2. Two writers interleaved: runs never overlap and each close returns its own tail.
    mount();
    afatfsFilePtr_t first = openFile("A.BIN", "w");
    afatfsFilePtr_t second = openFile("B.BIN", "w");
    assert(first && second);
    const uint32_t pairSize = 29 * PRE_CLUSTER_BYTES + 300;
    for (uint32_t offset = 0; offset < pairSize; offset += 700) {
        unsigned length = pairSize - offset < 700 ? pairSize - offset : 700;
        preFill(buffer, offset, length, 2);
        writeBytes(first, buffer, length);
        preFill(buffer, offset, length, 3);
        writeBytes(second, buffer, length);
    }
    closeFile(second);
    closeFile(first);
    unmount();
    mount();
    preCheckFile("A.BIN", pairSize, 2);
    preCheckFile("B.BIN", pairSize, 3);
    unmount();
    const char *names3[] = {"LOG     BIN", "A       BIN", "B       BIN"};
    preAudit(names3, 3);

    // 3. Truncate inside the last published cluster while a run is held: the release follows the on-disk chain,
    // run included, and the handle must not hand out the freed followers afterwards.
    const uint32_t cut0 = 3 * PRE_CLUSTER_BYTES + 5;
    mount();
    file = openFile("C.BIN", "w");
    assert(file);
    preWriteRecords(file, 0, 3 * PRE_CLUSTER_BYTES + 10, 4);
    assert(afatfs_fseek(file, (int32_t)cut0, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    uint32_t position;
    for (unsigned n = 0; !afatfs_ftell(file, &position); n++) {
        assert(n < 200000);
        pump();
    }
    completed = false;
    assert(afatfs_ftruncate(file, fileDone, &callbackContext));
    waitDone();
    // 4. Append again after the truncate, then overwrite inside and append past the old run.
    preWriteRecords(file, cut0, 5 * PRE_CLUSTER_BYTES, 4);
    assert(afatfs_fseek(file, 100, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    for (unsigned n = 0; !afatfs_ftell(file, &position); n++) {
        assert(n < 200000);
        pump();
    }
    preWriteRecords(file, 100, 200, 4);
    uint32_t cSize = cut0 + 5 * PRE_CLUSTER_BYTES;
    assert(afatfs_fseek(file, (int32_t)cSize, AFATFS_SEEK_SET, NULL, NULL) != AFATFS_OPERATION_FAILURE);
    for (unsigned n = 0; !afatfs_ftell(file, &position); n++) {
        assert(n < 200000);
        pump();
    }
    preWriteRecords(file, cSize, 20 * PRE_CLUSTER_BYTES, 4);
    cSize += 20 * PRE_CLUSTER_BYTES;
    preClose(file);
    // 5. Reopen for append: the closed file holds no run, a new one starts after its end.
    file = openFile("C.BIN", "a");
    assert(file);
    preWriteRecords(file, cSize, 2 * PRE_CLUSTER_BYTES + 5, 4);
    cSize += 2 * PRE_CLUSTER_BYTES + 5;
    preClose(file);
    unmount();
    mount();
    preCheckFile("C.BIN", cSize, 4);
    unmount();
    const char *names4[] = {"LOG     BIN", "A       BIN", "B       BIN", "C       BIN"};
    preAudit(names4, 4);

    // 6. Power cuts while logging: the published size never exceeds the chain, the chain exceeds it by less
    // than one run, nothing outside the chain leaks, and an append after the cut reuses the linked clusters.
    memcpy(preImage, media, sizeof(preImage));
    unsigned baseOccupied = preOccupied();
    uint32_t written;
    unsigned total = preLoggerCut(1000000, &written);
    unsigned cuts = 0;
    unsigned longer = 0;
    unsigned leaked = 0;
    for (unsigned cut = 1; cut < total; cut += total / 60 + 1) {
        preLoggerCut(cut, &written);
        cardPresent = true;
        mount();
        const fatDirectoryEntry_t *entry = preEntry("CUT     BIN");
        unsigned chain = entry ? preChain(entry) : 0;
        uint32_t size = entry ? entry->fileSize : 0;
        assert(chain >= preNeeded(size) && chain <= preNeeded(size) + AFATFS_PREALLOC_CLUSTERS);
        // A cut after a new run's EOC is durable but before the old tail links to it loses that run
        // (one cluster on the original path); chkdsk reclaims it.
        unsigned lost = preOccupied() - baseOccupied - chain;
        assert(preOccupied() >= baseOccupied + chain && lost <= AFATFS_PREALLOC_CLUSTERS);
        leaked += lost != 0;
        longer += chain > preNeeded(size);
        if (!entry) {
            unmount();
            continue;
        }
        file = openFile("CUT.BIN", "r");
        assert(file);
        static uint8_t check[96 * 1024];
        assert(size <= sizeof(check));
        readBytes(file, check, size);
        for (uint32_t index = 0; index < size; index++) {
            assert(check[index] == prePattern(index, 9) || check[index] == 0);
        }
        preClose(file);
        file = openFile("CUT.BIN", "a");
        assert(file);
        const uint32_t extra = 3 * PRE_CLUSTER_BYTES + 77;
        preWriteRecords(file, size, extra, 9);
        preClose(file);
        unmount();
        mount();
        entry = preEntry("CUT     BIN");
        assert(entry && entry->fileSize == size + extra);
        chain = preChain(entry);
        assert(chain >= preNeeded(size + extra) && chain <= preNeeded(size + extra) + AFATFS_PREALLOC_CLUSTERS);
        assert(preOccupied() == baseOccupied + lost + chain);
        file = openFile("CUT.BIN", "r");
        assert(file);
        readBytes(file, check, size + extra);
        for (uint32_t index = size; index < size + extra; index++) {
            assert(check[index] == prePattern(index, 9));
        }
        preClose(file);
        unmount();
        cuts++;
    }
    printf("FAT32 linked runs: logger, two writers, truncate, overwrite, append and %u power cuts (%u with a linked "
           "tail, %u with lost clusters): passed\n",
        cuts, longer, leaked);
}

#endif

static void exerciseFat(bool fat32, unsigned sectorsPerCluster)
{
    memset(media, 0, sizeof(media));
    memset(&io, 0, sizeof(io));
    unsigned count = fat32 ? 65530 : 9000;
    unsigned fatSectors = ((count + 2) * (fat32 ? 4 : 2) + 511) / 512;
    unsigned rootSectors = fat32 ? 0 : 32;
    unsigned heap = PARTITION + 1 + fatSectors * 2 + rootSectors;
    mbrPartitionEntry_t *part = (mbrPartitionEntry_t *)(media + 446);
    part->type = fat32 ? MBR_PARTITION_TYPE_FAT32 : MBR_PARTITION_TYPE_FAT16;
    part->lbaBegin = PARTITION;
    part->numSectors = heap - PARTITION + count * sectorsPerCluster;
    media[510] = 0x55;
    media[511] = 0xAA;
    uint8_t *boot = media + PARTITION * SECTOR;
    fatVolumeID_t *volume = (fatVolumeID_t *)boot;
    volume->jmpBoot[0] = 0xEB;
    volume->jmpBoot[1] = 0x3C;
    volume->jmpBoot[2] = 0x90;
    volume->fat.bytesPerSector = SECTOR;
    volume->fat.sectorsPerCluster = (uint8_t)sectorsPerCluster;
    volume->fat.reservedSectorCount = 1;
    volume->fat.numFATs = 2;
    volume->fat.totalSectors32 = part->numSectors;
    if (fat32) {
        volume->fat.fatDescriptor.fat32.FATSize32 = fatSectors;
        volume->fat.fatDescriptor.fat32.rootCluster = 2;
    } else {
        volume->fat.FATSize16 = (uint16_t)fatSectors;
        volume->fat.rootEntryCount = 512;
    }
    boot[510] = 0x55;
    boot[511] = 0xAA;
    for (unsigned n = 0; n < 2; n++) {
        uint8_t *table = media + (PARTITION + 1 + n * fatSectors) * SECTOR;
        if (fat32) {
            put32(table, 0x0FFFFFF8);
            put32(table + 4, 0x0FFFFFFF);
            put32(table + 8, 0x0FFFFFFF);
        } else {
            table[0] = 0xF8;
            table[1] = table[2] = table[3] = 0xFF;
        }
    }
    mount();
#if ASYNCFS_ENABLE_FATFS_API
    exerciseNewApi(false);
    exerciseMkdir(false, PARTITION);
    exerciseFinder(false);
    exerciseApiParity(false);
    exerciseChdirParent(false);
#endif
#ifdef TEST_LFN
    exerciseLfn();
#endif
    exerciseAccessProtection(false);
    exerciseCloseDurability();
    uint8_t data[2000];
    for (unsigned n = 0; n < sizeof(data); n++) {
        data[n] = (uint8_t)(n * 13);
    }
    afatfsFilePtr_t file = openFile("REGRESS.TXT", "w");
    assert(file);
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    mount();
    file = openFile("regress.txt", "r");
    assert(file);
    if (sectorsPerCluster == 4) {
        uint32_t position;
        assert(!io.pending && afatfs_ftell(file, &position));
        afatfs_fprefetch(file);
        assert(io.pending && !io.write);
        uint32_t firstSector = io.block;
        afatfs_fprefetch(file); // A repeated hint must not replace the pending read.
        assert(io.pending && io.block == firstSector);
        assert(afatfs_ftell(file, &position) && position == 0);
        while (io.pending) {
            pump();
        }
        uint32_t reusable = afatfs_getFreeBufferSpace();
        assert(afatfs_fread(file, data, 1) == 1);
        assert(afatfs_getFreeBufferSpace() == reusable - SECTOR); // Retained reader.
        for (unsigned n = 0; n < 3; n++) {
            unsigned alreadyRead = n == 0 ? 1 : 0;
            assert(afatfs_fread(file, data + n * SECTOR + alreadyRead, SECTOR - alreadyRead) == SECTOR - alreadyRead);
            assert(io.pending && !io.write && io.block == firstSector + n + 1);
            assert(afatfs_getFreeBufferSpace() == reusable - SECTOR); // Pending prefetch.
            // The handle can be idle while its speculative backend read is pending.
            assert(afatfs_ftell(file, &position) && position == (n + 1) * SECTOR);
            while (io.pending) {
                pump();
            }
        }
        assert(afatfs_fread(file, data + 3 * SECTOR, sizeof(data) - 3 * SECTOR) == sizeof(data) - 3 * SECTOR);
        assert(!io.pending);
        afatfs_fprefetch(file);
        assert(!io.pending); // EOF: no speculative read.
        for (unsigned n = 0; n < sizeof(data); n++) {
            assert(data[n] == (uint8_t)(n * 13));
        }
        assert(afatfs_fseek(file, 0, AFATFS_SEEK_SET, NULL, NULL) == AFATFS_OPERATION_SUCCESS);
        puts("prefetch automatic sector release, unchanged cursor and EOF: passed");
    }
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == (uint8_t)(n * 13));
    }
    if (sectorsPerCluster == 4) {
        closeFile(file);
        // Start with a cold cache and a read that outlives the close operations.
        unmount();
        mount();
        file = openFile("regress.txt", "r");
        assert(file);
        unsigned savedDelay = ioDelay;
        ioDelay = 100;
        assert(afatfs_isIdle() && !afatfs_canPowerOff());
        uint32_t position;
        afatfs_fprefetch(file);
        assert(io.pending && afatfs_ftell(file, &position));
        unsigned pendingDelay = io.delay;
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(io.delay == pendingDelay); // Queries must not poll or advance I/O.
        endWriteBusy = 3;
        assert(!afatfs_destroy(false));
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(io.pending);
        bool sawStopping = false;
        for (unsigned n = 0; !afatfs_destroy(false); n++) {
            assert(n < 200000);
            assert(!afatfs_canPowerOff());
            if (afatfs_getFilesystemState() == AFATFS_FILESYSTEM_STATE_STOPPING) {
                sawStopping = true;
                assert(!afatfs_isIdle());
            }
        }
        assert(sawStopping && !endWriteBusy);
        assert(!io.pending);
        assert(afatfs_isIdle() && afatfs_canPowerOff());
        ioDelay = savedDelay;
        mount();
        file = openFile("regress.txt", "r");
        assert(file);
        puts("shutdown waits for pending prefetch: passed");
        closeFile(file);
        file = openFile("regress.txt", "r+");
        assert(file);
        uint32_t available = afatfs_getFreeBufferSpace();
        assert(afatfs_getFileFreeBufferSpace(file) == available);
        for (unsigned n = 0; !afatfs_fwrite(file, data, 1); n++) {
            assert(n < 200000);
            pump();
        }
        assert(afatfs_getFreeBufferSpace() == available - 1);
        assert(afatfs_fwrite(file, data + 1, 36) == 36);
        assert(afatfs_getFreeBufferSpace() == available - 37);
        assert(afatfs_getFileFreeBufferSpace(file) == available - 37);
        assert(!afatfs_isIdle() && !afatfs_canPowerOff());
        assert(afatfs_fwrite(file, data + 37, SECTOR - 37) == SECTOR - 37);
        assert(afatfs_getFreeBufferSpace() == available - SECTOR); // Unlocked dirty buffer.
        assert(afatfs_getFileFreeBufferSpace(file) == available - SECTOR);
        for (unsigned n = 0; !afatfs_flush(); n++) {
            assert(n < 200000);
            pump();
        }
        assert(afatfs_getFreeBufferSpace() == available);
        assert(afatfs_getFileFreeBufferSpace(file) == available);
        puts("buffer space retained readers, pending reads, partial writes and flush: passed");
    }
    closeFile(file);
    file = openFile("regress.txt", "w");
    assert(file);
    closeFile(file);
    assert(afatfs_getFileFreeBufferSpace(file) == 0);
    file = openFile("regress.txt", "r+");
    assert(file);
    completed = false;
    assert(afatfs_funlink(file, done, &callbackContext));
    waitDone();
    assert(!openFile("regress.txt", "r"));
    completed = false;
    assert(afatfs_mkdir("SUBDIR", fileDone, &callbackContext));
    waitDone();
    assert(opened);
    afatfsFilePtr_t dir = opened;
    assert(afatfs_getFileFreeBufferSpace(dir) == 0);
    assert(afatfs_chdir(dir));
    closeFile(dir);
    file = openFile("CHILD.TXT", "w");
    assert(file);
    writeBytes(file, (const uint8_t *)"hello", 5);
    closeFile(file);
    assert(afatfs_chdir(NULL));
    unmount();
    mount();
    completed = false;
    assert(afatfs_mkdir("SUBDIR", fileDone, &callbackContext));
    waitDone();
    assert(opened);
    dir = opened;
    assert(afatfs_chdir(dir));
    closeFile(dir);
    file = openFile("CHILD.TXT", "r");
    assert(file);
    readBytes(file, data, 5);
    assert(memcmp(data, "hello", 5) == 0);
    closeFile(file);
    assert(afatfs_chdir(NULL));
    unmount();
    mount();
    file = openFile("PWRREAD.BIN", "w");
    assert(file);
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    mount();
    exerciseConcurrentPowerOff("PWRREAD.BIN", 0, 0);
    mount();
    exerciseBackendFailure(FAIL_WRITE_CALLBACK, TARGET_DATA, 0, 0);
    mount();
    exerciseBackendFailure(FAIL_WRITE_SUBMIT, TARGET_DATA, 0, 0);
    mount();
    exerciseBackendFailure(FAIL_END_WRITE, TARGET_STOP, 0, 0);
    mount();
    exerciseFailedPrefetch("PWRREAD.BIN");
#ifdef TEST_LFN
    if (fat32) {
        exerciseFatJournalFailures(heap, sectorsPerCluster);
    }
#endif
    exerciseFatMediaRemoval();
#if ASYNCFS_ENABLE_FATFS_API && !defined(AFATFS_USE_FREEFILE)
    // Fill every free FAT entry in both copies, keeping existing chains.
    for (unsigned copy = 0; copy < 2; copy++) {
        uint8_t *table = media + (PARTITION + 1 + copy * fatSectors) * SECTOR;
        for (unsigned number = 2; number < count + 2; number++) {
            if (fat32 && !get32(table + number * 4)) {
                put32(table + number * 4, 0x0FFFFFFF);
            } else if (!fat32 && !table[number * 2] && !table[number * 2 + 1]) {
                table[number * 2] = 0xFF;
                table[number * 2 + 1] = 0xFF;
            }
        }
    }
    mount();
    exerciseMkdirFull();
    unmount();
#endif
    printf("FAT%u regression (%u sectors/cluster): passed\n", fat32 ? 32 : 16, sectorsPerCluster);
}
#define GPT_START 2048U
#define GPT_LAST ((uint32_t)(sizeof(media) / SECTOR - 1))
static uint32_t gptCRC(const uint8_t *bytes, unsigned length)
{
    uint32_t value = UINT32_MAX;
    for (unsigned n = 0; n < length; n++) {
        value ^= bytes[n];
        for (unsigned bit = 0; bit < 8; bit++) {
            value = value & 1 ? (value >> 1) ^ 0xEDB88320U : value >> 1;
        }
    }
    return value ^ UINT32_MAX;
}
static void gptHeaderCRC(uint8_t *header)
{
    put32(header + 16, 0);
    put32(header + 16, gptCRC(header, get32(header + 12)));
}
static void gptRefresh(void)
{
    const uint32_t locations[] = {1, GPT_LAST};
    for (unsigned n = 0; n < 2; n++) {
        uint8_t *header = media + locations[n] * SECTOR;
        put32(header + 88, gptCRC(media + get32(header + 72) * SECTOR, get32(header + 80) * get32(header + 84)));
        gptHeaderCRC(header);
    }
}
static void formatGPT(unsigned entrySize, unsigned count, unsigned tableLBA, bool readOnly)
{
    format(false);
    memmove(media + GPT_START * SECTOR, media + PARTITION * SECTOR, VOLUME_SECTORS * SECTOR);
    memset(media, 0, GPT_START * SECTOR);
    uint8_t *boot = media + GPT_START * SECTOR;
    ((fatVolumeID_t *)boot)->exFat.partitionOffset = GPT_START;
    uint32_t sum = 0;
    for (unsigned n = 0; n < 11 * SECTOR; n++) {
        if (n != 106 && n != 107 && n != 112) {
            sum = (sum >> 1 | sum << 31) + boot[n];
        }
    }
    for (unsigned n = 0; n < SECTOR; n += 4) {
        put32(boot + 11 * SECTOR + n, sum);
    }
    memcpy(boot + 12 * SECTOR, boot, 12 * SECTOR);
    mbrPartitionEntry_t *pmbr = (mbrPartitionEntry_t *)(media + 446);
    pmbr->type = MBR_PARTITION_TYPE_GPT;
    pmbr->lbaBegin = 1;
    pmbr->numSectors = GPT_LAST;
    media[510] = 0x55;
    media[511] = 0xAA;
    unsigned bytes = entrySize * count;
    unsigned sectors = (bytes + 511) / 512;
    if (sectors < 32) {
        sectors = 32;
    }
    uint8_t *table = media + tableLBA * SECTOR;
    static const uint8_t basic[16] = {
        0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
    // A reserved partition and an NTFS Basic Data partition precede exFAT.
    table[0] = 0x19;
    table[16] = 1;
    put32(table + 32, tableLBA + sectors);
    put32(table + 40, tableLBA + sectors + 15);
    uint8_t *ntfs = table + entrySize;
    memcpy(ntfs, basic, 16);
    ntfs[16] = 2;
    put32(ntfs + 32, tableLBA + sectors + 16);
    put32(ntfs + 40, tableLBA + sectors + 31);
    memcpy(media + (tableLBA + sectors + 16) * SECTOR + 3, "NTFS    ", 8);
    uint8_t *entry = table + (count - 1) * entrySize;
    memcpy(entry, basic, 16);
    entry[16] = 3;
    put32(entry + 32, GPT_START);
    put32(entry + 40, GPT_START + VOLUME_SECTORS - 1);
    if (readOnly) {
        entry[55] = 0x10;
    }
    memcpy(media + (GPT_LAST - sectors) * SECTOR, table, bytes);
    const uint32_t locations[] = {1, GPT_LAST};
    for (unsigned n = 0; n < 2; n++) {
        uint8_t *header = media + locations[n] * SECTOR;
        memcpy(header, "EFI PART", 8);
        put32(header + 8, 0x10000);
        put32(header + 12, 92);
        put32(header + 24, locations[n]);
        put32(header + 32, locations[1 - n]);
        put32(header + 40, tableLBA + sectors);
        put32(header + 48, GPT_LAST - sectors - 1);
        header[56] = 0x73;
        put32(header + 72, n ? GPT_LAST - sectors : tableLBA);
        put32(header + 80, count);
        put32(header + 84, entrySize);
    }
    gptRefresh();
}
static void checkGPTWorkload(void)
{
    uint8_t *prefix = malloc(GPT_START * SECTOR);
    uint8_t *backup = malloc(257 * SECTOR);
    assert(prefix && backup);
    memcpy(prefix, media, GPT_START * SECTOR);
    memcpy(backup, media + (GPT_LAST - 256) * SECTOR, 257 * SECTOR);
    mount();
    assert(!afatfs_isReadOnly());
    afatfsFilePtr_t file = openFile("existing.bin", "r");
    assert(file);
    uint8_t data[1200];
    readBytes(file, data, 700);
    for (unsigned n = 0; n < 700; n++) {
        assert(data[n] == (n < 500 ? 0xAB : 0));
    }
    closeFile(file);
    file = openFile("GPT write.bin", "w");
    assert(file);
    memset(data, 0x65, sizeof(data));
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    assert(!(media[GPT_START * SECTOR + 106] & 2));
    mount();
    file = openFile("GPT write.bin", "r");
    assert(file);
    uint32_t size;
    assert(afatfs_fGetSize(file, &size) && size == sizeof(data));
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x65);
    }
    closeFile(file);
    unmount();
    assert(!memcmp(prefix, media, GPT_START * SECTOR));
    assert(!memcmp(backup, media + (GPT_LAST - 256) * SECTOR, 257 * SECTOR));
    free(prefix);
    free(backup);
}
static void rejectGPT(void)
{
    unsigned before = submittedWrites;
    afatfs_init();
    for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_FATAL; n++) {
        assert(n < 200000 && afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY);
        afatfs_poll();
        assert(!afatfs_canPowerOff());
    }
    assert(submittedWrites == before && afatfs_getLastError() == AFATFS_ERROR_BAD_MBR);
    assert(!afatfs_destroy(false));
    assert(afatfs_destroy(true));
}
static void exerciseGPT(void)
{
    assert(gptCRC((const uint8_t *)"123456789", 9) == 0xCBF43926);
    const unsigned sizes[] = {128, 256, 512, 1024};
    for (unsigned n = 0; n < 4; n++) {
        formatGPT(sizes[n], 128, 2, false);
        checkGPTWorkload();
    }
    formatGPT(128, 3, 2, false);
    checkGPTWorkload(); // Few declared entries, with the reserved 16-KiB space.
    formatGPT(128, 129, 8, false);
    checkGPTWorkload(); // Non-default array LBA and partial final sector.
    formatGPT(128, 128, 2, false);
    ((mbrPartitionEntry_t *)(media + 446))->numSectors = UINT32_MAX;
    checkGPTWorkload();
    // Recovery from a damaged primary header or array does not rewrite either GPT copy.
    for (unsigned n = 0; n < 3; n++) {
        formatGPT(128, 128, 2, false);
        if (n == 0) {
            media[SECTOR] ^= 1;
        } else if (n == 1) {
            media[SECTOR + 16] ^= 1;
        } else {
            media[2 * SECTOR + 16383] ^= 1;
        }
        checkGPTWorkload();
    }
    formatGPT(128, 128, 2, false);
    media[GPT_LAST * SECTOR] ^= 1;
    checkGPTWorkload();
    // A protective MBR is authoritative even if a hybrid entry advertises a supported legacy partition.
    formatGPT(128, 128, 2, false);
    mbrPartitionEntry_t *hybrid = (mbrPartitionEntry_t *)(media + 462);
    hybrid->type = MBR_PARTITION_TYPE_EXFAT;
    hybrid->lbaBegin = 100;
    hybrid->numSectors = 10;
    checkGPTWorkload();
    for (unsigned problem = 0; problem < 13; problem++) {
        formatGPT(128, 128, 2, false);
        const uint32_t headers[] = {1, GPT_LAST};
        for (unsigned n = 0; n < 2; n++) {
            uint8_t *header = media + headers[n] * SECTOR;
            uint8_t *table = media + get32(header + 72) * SECTOR;
            uint8_t *entry = table + 127 * 128;
            switch (problem) {
                case 0:
                    header[0] ^= 1;
                    break;
                case 1:
                    table[16383] ^= 1;
                    continue; // Keep the now-invalid CRC.
                case 2:
                    put32(header + 84, 96);
                    break;
                case 3:
                    put32(header + 80, UINT32_MAX);
                    break;
                case 4:
                    put32(header + 80, 0);
                    break;
                case 5:
                    put32(header + 76, 1);
                    break; // Array LBA above the backend address range.
                case 6:
                    put32(entry + 36, 1);
                    break;
                case 7:
                    put32(entry + 40, GPT_START - 1);
                    break;
                case 8:
                    put32(entry + 32, 1);
                    break;
                case 9:
                    put32(header + 24, 99);
                    break;
                case 10:
                    put32(header + 12, 80);
                    break;
                case 11:
                    put32(header + 52, UINT32_MAX);
                    break;
                case 12:
                    put32(table + 32, GPT_START);
                    put32(table + 40, GPT_START + 2);
                    break; // Overlap.
            }
            put32(header + 88, gptCRC(table, 16384));
            gptHeaderCRC(header);
        }
        rejectGPT();
    }
    for (unsigned dirty = 0; dirty < 2; dirty++) {
        formatGPT(128, 128, 2, true);
        media[GPT_START * SECTOR + 106] |= (uint8_t)(dirty * 2);
        mount();
        assert(afatfs_isReadOnly() && submittedWrites == 0);
        afatfsFilePtr_t file = openFile("existing.bin", "r");
        assert(file);
        assert(!openFile("DENIED.BIN", "w") && !afatfs_ftruncate(file, NULL, NULL));
        closeFile(file);
        unmount();
        assert(submittedWrites == 0);
        assert((media[GPT_START * SECTOR + 106] & 2) == dirty * 2);
    }
    for (unsigned failure = FAIL_READ_CALLBACK; failure <= FAIL_READ_SUBMIT; failure += 2) {
        formatGPT(128, 128, 2, false);
        afatfs_init();
        backendFailure.kind = (backendFailure_e)failure;
        backendFailure.target = TARGET_PREFETCH;
        backendFailure.sector = 2;
        for (unsigned n = 0; backendFailure.hits < 3; n++) {
            assert(n < 200000 && !submittedWrites);
            pump();
        }
        backendFailure.kind = FAIL_NONE;
        for (unsigned n = 0; afatfs_getFilesystemState() != AFATFS_FILESYSTEM_STATE_READY; n++) {
            assert(n < 200000);
            pump();
        }
        unmount();
    }
    formatGPT(128, 128, 2, false);
    afatfs_init();
    for (unsigned n = 0; !(io.pending && io.block == 2); n++) {
        assert(n < 200000);
        pump();
    }
    retiredCompletion_t retired = removeTestCard(0, NULL);
    assert(submittedWrites == 0);
    mountReinsertedCard(&retired);
    unmount();
    puts("GPT exFAT: 12 layouts/recovery cases, 13 corruptions, read-only, I/O retry and reinsertion passed");
}

#if ASYNCFS_ENABLE_FATFS_API
static void exerciseApiRecovery(void)
{
    format(false);
    mount();
    afatfsRequest_t request;
    uint8_t data[1200];
    memset(data, 0x68, sizeof(data));
    afatfsFilePtr_t file = openFile("APIKEEP.BIN", "w");
    assert(file);
    writeBytes(file, data, sizeof(data));
    closeFile(file);
    unmount();
    mount();
    file = openFile("APIKEEP.BIN", "r");
    assert(file);
    afatfs_fprefetch(file);
    assert(io.pending && !io.write);
    backendFailure.kind = FAIL_READ_CALLBACK;
    backendFailure.target = TARGET_PREFETCH;
    backendFailure.sector = io.block;
    backendFailure.hits = 0;
    completed = false;
    assert(afatfs_read(&request, file, data, sizeof(data), apiDone, &callbackContext));
    for (unsigned n = 0; backendFailure.hits < 3; n++) {
        assert(n < 200000);
        afatfs_poll();
        assert(!request.complete && !request.transferred && !afatfs_canPowerOff());
    }
    backendFailure.kind = FAIL_NONE;
    waitRequest(&request, AFATFS_ERROR_NONE);
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x68);
    }
    closeFile(file);
    const backendFailure_e failures[] = {FAIL_WRITE_SUBMIT, FAIL_WRITE_CALLBACK};
    for (unsigned f = 0; f < 2; f++) {
        completed = false;
        assert(afatfs_rename(&request, "APIKEEP.BIN", "RENFAIL.BIN", apiDone, &callbackContext));
        backendFailure.kind = failures[f];
        backendFailure.target = TARGET_STOP;
        backendFailure.hits = 0;
        for (unsigned n = 0; backendFailure.hits < 3; n++) {
            assert(n < 200000);
            afatfs_poll();
            assert(!request.complete && !afatfs_canPowerOff());
        }
        backendFailure.kind = FAIL_NONE;
        waitRequest(&request, AFATFS_ERROR_NONE);
        API_TEST(afatfs_rename(&request, "RENFAIL.BIN", "APIKEEP.BIN", apiDone, &callbackContext), AFATFS_ERROR_NONE);
    }
    completed = false;
    assert(afatfs_rename(&request, "APIKEEP.BIN", "APINEW.BIN", apiDone, &callbackContext));
    for (unsigned n = 0; !(request.phase == 4 && io.pending && io.write); n++) {
        assert(n < 200000 && !request.complete);
        afatfs_poll();
    }
    retiredCompletion_t retired = removeTestCard(2, NULL);
    assert(request.complete && request.result == AFATFS_ERROR_MEDIA_REMOVED && !completed);
    mountReinsertedCard(&retired);
    assert(!completed);
    file = openFile("APIKEEP.BIN", "r");
    assert(file);
    memset(data, 0, sizeof(data));
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == 0x68);
    }
    closeFile(file);
    afatfsFileInfo_t info;
    API_TEST(afatfs_stat(&request, "APINEW.BIN", &info, apiDone, &callbackContext), AFATFS_ERROR_NOT_FOUND);
    unmount();
    puts(
        "extended API recovery: read/write backend retries, interrupted rename, torn sector and stale callbacks passed");
}
static void exerciseBenignRename(void)
{
    format(false);
    uint8_t *set = cluster(5) + 64;
    uint8_t benign[32];
    memset(benign, 0xA7, sizeof(benign));
    benign[0] = 0xE0;
    ((exFatFileEntry_t *)set)->numOfEntries = 3;
    memcpy(set + 96, benign, 32);
    set[128] = 0;
    ((exFatFileEntry_t *)set)->checksum = checksum(set, 128);
    mount();
    afatfsRequest_t request;
    char large[256];
    memset(large, 'z', sizeof(large));
    memcpy(large + 251, ".bin", 5);
    unsigned before = submittedWrites;
    API_TEST(afatfs_rename(&request, "existing.bin", large, apiDone, &callbackContext), AFATFS_ERROR_UNSUPPORTED);
    assert(submittedWrites == before);
    char name[128];
    memset(name, 'n', sizeof(name));
    memcpy(name + 123, ".bin", 5);
    API_TEST(afatfs_rename(&request, "existing.bin", name, apiDone, &callbackContext), AFATFS_ERROR_NONE);
    unmount();
    mount();
    afatfsFilePtr_t file = openFile(name, "r");
    assert(file);
    afatfsDirEntry_t stream;
    fileInfoWait(file, &stream);
    // Only the primary and stream entries are kept in the handle: follow the root chain to the published set.
    {
        const uint8_t *entries[64 * 16];
        unsigned entryCount = 0;
        for (uint32_t chain = 2; chain >= 2 && chain < CLUSTERS + 2 && entryCount < 64 * 16;
             chain = get32(media + (PARTITION + FAT_OFFSET) * SECTOR + chain * 4)) {
            for (unsigned k = 0; k < 16; k++) {
                entries[entryCount++] = cluster(chain) + k * 32;
            }
        }
        bool found = false;
        for (unsigned k = 0; k + 11 < entryCount; k++) {
            if (entries[k][0] == EXFAT_DIR_FILEDIR && entries[k][1] == 11) {
                assert(!memcmp(entries[k + 11], benign, 32));
                found = true;
            }
        }
        assert(found);
    }
    assert(stream.fileSize == 700 && stream.validSize == 500 && stream.contiguous);
    uint8_t data[700];
    readBytes(file, data, sizeof(data));
    for (unsigned n = 0; n < sizeof(data); n++) {
        assert(data[n] == (n < 500 ? 0xAB : 0));
    }
    closeFile(file);
    unmount();
    puts(
        "extended API rename: benign secondary entries, NoFatChain and VDL preserved; oversized entry sets rejected without writes");
}

static void exerciseFormatApi(void)
{
    const fatFilesystemType_e types[] = {
        FAT_FILESYSTEM_TYPE_FAT16,
        FAT_FILESYSTEM_TYPE_FAT32,
#ifndef TEST_FAT_ONLY
        FAT_FILESYSTEM_TYPE_EXFAT,
        FAT_FILESYSTEM_TYPE_EXFAT,
        FAT_FILESYSTEM_TYPE_FAT16,
#endif
    };
    for (unsigned n = 0; n < sizeof(types) / sizeof(types[0]); n++) {
        assert(afatfs_canPowerOff());
        afatfsRequest_t request;
        afatfsPartitionOptions_t partitions;
        memset(&partitions, 0, sizeof(partitions));
        partitions.gpt = n == 3;
        partitions.sectorCount = (uint32_t)(sizeof(media) / SECTOR);
        partitions.start[0] = 2048;
        partitions.length[0] = partitions.sectorCount - 2048 - 33;
        partitions.type[0] = types[n] == FAT_FILESYSTEM_TYPE_EXFAT ? MBR_PARTITION_TYPE_EXFAT
            : types[n] == FAT_FILESYSTEM_TYPE_FAT32                ? MBR_PARTITION_TYPE_FAT32
                                                                   : MBR_PARTITION_TYPE_FAT16;
        partitions.diskGuid[0] = 0x52;
        partitions.diskGuid[15] = 0xC1;
        completed = false;
        holdIO = true;
        assert(afatfs_fdisk(&request, &partitions, apiDone, &callbackContext));
        for (unsigned p = 0; p < 16; p++) {
            afatfs_poll();
            assert(!request.complete && !afatfs_isIdle() && !afatfs_canPowerOff());
        }
        holdIO = false;
        if (!n) {
            backendFailure.kind = FAIL_WRITE_CALLBACK;
            backendFailure.target = TARGET_STOP;
            backendFailure.hits = 0;
            for (unsigned p = 0; backendFailure.hits < 3; p++) {
                assert(p < 200000);
                afatfs_poll();
                assert(!request.complete && !afatfs_canPowerOff());
            }
            backendFailure.kind = FAIL_NONE;
        }
        waitRequest(&request, AFATFS_ERROR_NONE);
        assert(afatfs_canPowerOff());
        if (!partitions.gpt) {
            assert(memcmp(media + SECTOR, "EFI PART", 8) &&
                memcmp(media + (partitions.sectorCount - 1) * SECTOR, "EFI PART", 8));
        }
        afatfsFormatOptions_t options = {types[n], partitions.start[0], partitions.length[0], 0, 0x12345678};
        completed = false;
        assert(afatfs_mkfs(&request, &options, apiDone, &callbackContext));
        if (!n) {
            backendFailure.kind = FAIL_WRITE_SUBMIT;
            backendFailure.target = TARGET_STOP;
            backendFailure.hits = 0;
            for (unsigned p = 0; backendFailure.hits < 3; p++) {
                assert(p < 200000);
                afatfs_poll();
                assert(!request.complete && !afatfs_canPowerOff());
            }
            backendFailure.kind = FAIL_NONE;
        }
        waitRequest(&request, AFATFS_ERROR_NONE);
        assert(afatfs_canPowerOff() && !io.pending);
        // Free data is deliberately nonzero: directory growth must initialize it, and exFAT VDL must hide it.
        fatVolumeID_t *boot = (fatVolumeID_t *)(media + options.startSector * SECTOR);
        uint32_t freeSector;
        if (types[n] == FAT_FILESYSTEM_TYPE_EXFAT) {
            freeSector = options.startSector + boot->exFat.clusterHeapOffset +
                (boot->exFat.rootDirectoryCluster - 1) * (1U << boot->exFat.sectorsPerClusterShift);
        } else {
            bool fat32 = types[n] == FAT_FILESYSTEM_TYPE_FAT32;
            freeSector = options.startSector + boot->fat.reservedSectorCount +
                2 * (fat32 ? boot->fat.fatDescriptor.fat32.FATSize32 : boot->fat.FATSize16) +
                (fat32 ? boot->fat.sectorsPerCluster : 32);
        }
        assert(freeSector < options.startSector + options.sectorCount);
        memset(media + freeSector * SECTOR, 0xA5, (options.startSector + options.sectorCount - freeSector) * SECTOR);
        mount();
        assert(!afatfs_isReadOnly());
        unsigned before = submittedWrites;
        assert(!afatfs_fdisk(&request, &partitions, apiDone, &callbackContext));
        assert(!afatfs_mkfs(&request, &options, apiDone, &callbackContext));
        assert(submittedWrites == before);
        afatfsVolumeInfo_t volume;
        API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
        assert(volume.serial == options.serial);
        if (types[n] != FAT_FILESYSTEM_TYPE_FAT16) {
            unsigned fills =
                types[n] == FAT_FILESYSTEM_TYPE_EXFAT ? 3 : 16 - (afatfs_getContiguousFreeSpace() ? 1U : 0U);
            for (unsigned p = 0; p < fills; p++) {
                char name[64];
                if (types[n] == FAT_FILESYSTEM_TYPE_EXFAT && p) {
                    snprintf(name, sizeof(name), "label full directory %u.bin", p);
                } else {
                    snprintf(name, sizeof(name), "FILL%04u", p);
                }
                afatfsFilePtr_t file = openFile(name, "w");
                assert(file);
                closeFile(file);
            }
            API_TEST(afatfs_setlabel(&request, "FULLROOT", apiDone, &callbackContext), AFATFS_ERROR_NONE);
            API_TEST(afatfs_getlabel(&request, &volume, apiDone, &callbackContext), AFATFS_ERROR_NONE);
            assert(!strcmp(volume.label, "FULLROOT"));
        }
        exerciseNewApi(types[n] == FAT_FILESYSTEM_TYPE_EXFAT);
        exerciseMkdir(types[n] == FAT_FILESYSTEM_TYPE_EXFAT, options.startSector);
        exerciseFinder(types[n] == FAT_FILESYSTEM_TYPE_EXFAT);
        exerciseApiParity(types[n] == FAT_FILESYSTEM_TYPE_EXFAT);
        exerciseChdirParent(types[n] == FAT_FILESYSTEM_TYPE_EXFAT);
        const char *imageDirectory = getenv("AFATFS_API_IMAGE_DIR");
        if (imageDirectory) {
            uint8_t payload[2003];
            for (unsigned p = 0; p < sizeof(payload); p++) {
                payload[p] = (uint8_t)(p * 17 + 55);
            }
            afatfsFilePtr_t verify = openFile("VERIFY.BIN", "w");
            assert(verify);
            writeBytes(verify, payload, sizeof(payload));
            closeFile(verify);
            API_TEST(afatfs_utime(&request, "VERIFY.BIN", 0x58221883, apiDone, &callbackContext), AFATFS_ERROR_NONE);
            API_TEST(afatfs_setlabel(&request, "APIVAL", apiDone, &callbackContext), AFATFS_ERROR_NONE);
        }
        if (types[n] == FAT_FILESYSTEM_TYPE_FAT32) {
            backendFailure.kind = FAIL_WRITE_CALLBACK;
            backendFailure.target = TARGET_PREFETCH;
            backendFailure.sector = options.startSector + 1;
            backendFailure.hits = 0;
            for (unsigned p = 0; backendFailure.hits < 3; p++) {
                assert(p < 200000 && !afatfs_destroy(false));
                assert(!afatfs_canPowerOff());
                pump();
            }
            backendFailure.kind = FAIL_NONE;
        }
        unmount();
        if (types[n] == FAT_FILESYSTEM_TYPE_FAT32) {
            assert(get32(media + (options.startSector + 1) * SECTOR + 488) == UINT32_MAX);
            assert(get32(media + (options.startSector + 7) * SECTOR + 488) == UINT32_MAX);
        }
        if (imageDirectory) {
            char path[512];
            snprintf(path, sizeof(path), "%s/api-fat%u-%s.img", imageDirectory, (unsigned)types[n],
                partitions.gpt ? "gpt" : "mbr");
            FILE *image = fopen(path, "wb");
            assert(image && fwrite(media, 1, sizeof(media), image) == sizeof(media));
            assert(!fclose(image));
        }
        printf("format API: FAT type %u, %s, remount/workload and pending-I/O guards passed\n", (unsigned)types[n],
            partitions.gpt ? "GPT" : "MBR");
    }
}

#endif

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    assert(!afatfs_isIdle() && !afatfs_canPowerOff());
    assert(sizeof(exFatFileEntry_t) == 32 && sizeof(exFatStreamEntry_t) == 32 && sizeof(exFatUpTableEntry_t) == 32);
    assert(offsetof(exFatStreamEntry_t, firstCluster) == 20);
    assert(offsetof(fatVolumeID_t, exFat.bytesPerSectorShift) == 108);
    assert(fat_unicodeToUpperCase('z') == 'Z' && fat_unicodeToUpperCase(0x00E1) == 0x00C1);
    assert(exFat_nameHash("existing.bin") == nameHash("existing.bin"));
#ifndef TEST_FAT_ONLY
    exerciseGPT();
    exerciseApiRecovery();
    exerciseBenignRename();
    format(false);
    mount();
    exerciseNewApi(true);
    
    exerciseAccessProtection(true);
    exerciseSmallRecordLogger();
    unmount();
    exercise(false);
    ioDelay = 5;
    exercise(true);
    exerciseBitmapAndContiguousDelete();
    exerciseConcurrent();
    exerciseUnsupportedMetadata();
    exerciseDirtyMount();
    exerciseSync();
    exerciseInterruptedRecovery();
    exerciseJournalBackendFailures();
    exerciseJournalPowerOff();
#if ASYNCFS_ENABLE_FATFS_API
    format(false);
    mount();
    exerciseMkdir(true, PARTITION);
    exerciseFinder(true);
    exerciseApiParity(true);
    exerciseChdirParent(true);
    unmount();
    exerciseFinderNoFatChain();
    for (uint32_t number = 2; number < CLUSTERS + 2; number++) {
        occupied(number);
    }
    mount();
    exerciseMkdirFull();
    unmount();
#endif
#if defined(AFATFS_ENABLE_JOURNAL) && AFATFS_JOURNAL_COMMIT_INTERVAL > 1
    exerciseLazyCommitPowerCut();
#endif
#if AFATFS_PREALLOC_CLUSTERS > 1
    exerciseExfatRuns();
#endif
    exerciseExFatMediaRemoval();
    exerciseUntrustedHandoffs();
    rejectCorruption(108, 32, true); // Invalid shift, without undefined shifts in the parser.
    rejectCorruption(3, 'N', true);  // Partition type 07 alone does not identify exFAT.
    rejectCorruption(110, 2, true);  // TexFAT is not silently treated as ordinary exFAT.
    rejectCorruption(120, 1, false); // Boot checksum mismatch.
    puts("exFAT malformed boot sectors: passed");
#endif
#ifdef TEST_FAT_ONLY
    formatGPT(128, 128, 2, false);
    rejectGPT(); // GPT/exFAT remains opt-in.
#endif
    exerciseFat(false, 1);
    exerciseFat(false, 4);
    exerciseFat(true, 1);
#ifndef AFATFS_USE_FREEFILE
    exerciseFatPrealloc(); // The freefile would span the whole volume, past the simulated media.
#endif
#if ASYNCFS_ENABLE_FATFS_API
    exerciseFormatApi();
#endif
    assert(afatfs_destroy(true));
    assert(!afatfs_isIdle() && !afatfs_canPowerOff());
    puts("global idle and clean power-off status: passed");
    return 0;
}
