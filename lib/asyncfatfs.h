#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "asyncfatfs_config.h"
#include "fat_standard.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct afatfsFile_t *afatfsFilePtr_t;

typedef enum {
    AFATFS_FILESYSTEM_STATE_UNKNOWN,
    AFATFS_FILESYSTEM_STATE_FATAL,
    AFATFS_FILESYSTEM_STATE_INITIALIZATION,
    AFATFS_FILESYSTEM_STATE_READY,
    // Successfully deinitialized by afatfs_destroy(false); existing values are unchanged.
    AFATFS_FILESYSTEM_STATE_STOPPED,
    AFATFS_FILESYSTEM_STATE_STOPPING,
    AFATFS_FILESYSTEM_STATE_CLOSING,
    AFATFS_FILESYSTEM_STATE_REMOVED,
} afatfsFilesystemState_e;

typedef enum {
    AFATFS_OPERATION_IN_PROGRESS,
    AFATFS_OPERATION_SUCCESS,
    AFATFS_OPERATION_FAILURE,
} afatfsOperationStatus_e;

typedef enum {
    AFATFS_ERROR_NONE = 0,
    AFATFS_ERROR_GENERIC = 1,
    AFATFS_ERROR_BAD_MBR = 2,
    AFATFS_ERROR_BAD_FILESYSTEM_HEADER = 3,
    AFATFS_ERROR_RECOVERY_REQUIRED = 4,
    AFATFS_ERROR_BACKEND_IO = 5,
    AFATFS_ERROR_MEDIA_REMOVED = 6,
    AFATFS_ERROR_BUSY,
    AFATFS_ERROR_INVALID_OBJECT,
    AFATFS_ERROR_INVALID_NAME,
    AFATFS_ERROR_NOT_FOUND,
    AFATFS_ERROR_EXISTS,
    AFATFS_ERROR_DENIED,
    AFATFS_ERROR_NOT_EMPTY,
    AFATFS_ERROR_NO_SPACE,
    AFATFS_ERROR_UNSUPPORTED,
    AFATFS_ERROR_INVALID_PARAMETER,
    AFATFS_ERROR_CANCELED
} afatfsError_e;

typedef struct afatfsDirEntryPointer_t {
    uint32_t sectorNumberPhysical;
    int16_t entryIndex;
} afatfsDirEntryPointer_t;

// Incremental VFAT parser; filename assembly uses the caller's buffer.
typedef struct afatfsLongNameState_t {
    uint8_t remaining;
    uint8_t checksum;
    uint8_t count;
    uint8_t length;
    bool matched : 1;
    bool ascii : 1;
} afatfsLongNameState_t;

// Kind of directory entry reported by afatfs_findNext, identical for FAT and exFAT.
typedef enum {
    AFATFS_DIR_ENTRY_FILE,         // File or directory
    AFATFS_DIR_ENTRY_EMPTY,        // Deleted or unused entry
    AFATFS_DIR_ENTRY_TERMINATOR,   // End-of-directory marker: stop and call afatfs_findLast
    AFATFS_DIR_ENTRY_VOLUME_LABEL, // Volume label
    AFATFS_DIR_ENTRY_OTHER         // exFAT metadata entry: allocation bitmap, up-case table, GUID, vendor
} afatfsDirEntryKind_e;

// Readable-name capacity of afatfsDirEntry_t: a full long name with LFN or exFAT, otherwise "NAME.EXT".
#if defined(ASYNCFS_ENABLE_EXFAT) || defined(ASYNCFS_ENABLE_LFN)
#define AFATFS_DIR_ENTRY_NAME_SIZE FAT_LONG_FILENAME_LENGTH
#else
#define AFATFS_DIR_ENTRY_NAME_SIZE (FAT_FILENAME_LENGTH + 2) // Eight + dot + three + terminator.
#endif

// Filesystem-neutral view of a directory entry, shared by afatfs_findNext and afatfs_fGetFileInfo: one file or
// directory with its whole name (FAT long-name slots and exFAT secondary entries included), or one empty,
// terminator, label or metadata entry.
// Dates use the packed FAT encoding (date << 16 | time), which exFAT timestamps share.
typedef struct afatfsDirEntry_t {
    uint32_t firstCluster;
    uint32_t fileSize;  // Bytes of file data; 0 for directories on both filesystems.
    uint32_t validSize; // Bytes written: exFAT ValidDataLength, equal to fileSize on FAT.
    uint32_t created;
    uint32_t modified;
    uint16_t accessedDate;
    uint8_t attrib; // FAT_FILE_ATTRIBUTE_* flags.
    uint8_t kind;   // afatfsDirEntryKind_e.
    // Known contiguous: exFAT NoFatChain allocation; always false on FAT, which records no such flag.
    bool contiguous : 1;
    // FAT: the on-disk 8.3 name or alias. exFAT: the same 8.3 form when the name fits it, otherwise blank.
    char fileName[FAT_FILENAME_LENGTH];
    // Readable name: the long name (FAT with LFN, exFAT), else "name.ext" as readdir shows it; the label for a
    // volume label; otherwise empty. Characters outside ASCII read as '?'.
    char name[AFATFS_DIR_ENTRY_NAME_SIZE];
} afatfsDirEntry_t;

// Caller-owned directory listing state. The private fields hold a partly read FAT long name or exFAT
// entry set across cache misses.
typedef struct afatfsFinder_t {
    afatfsDirEntryPointer_t position;
    afatfsDirEntry_t entry;
    uint16_t checksum;
    uint16_t expectedChecksum;
    uint32_t dataSize; // Allocation of the last exFAT entry set, which a directory walk follows.
    uint16_t nameHash;
    uint8_t remaining;
    uint8_t entryIndex;
    uint8_t nameLength;
#ifdef ASYNCFS_ENABLE_LFN
    afatfsLongNameState_t longName;
#endif
} afatfsFinder_t;

typedef enum {
    AFATFS_SEEK_SET,
    AFATFS_SEEK_CUR,
    AFATFS_SEEK_END,
} afatfsSeek_e;

typedef void (*afatfsFileCallback_t)(afatfsFilePtr_t file, void *user);
typedef void (*afatfsCallback_t)(void *user);

bool afatfs_fopen(const char *fileName, const char *mode, afatfsFileCallback_t complete, void *user);
bool afatfs_ftruncate(afatfsFilePtr_t file, afatfsFileCallback_t callback, void *user);
bool afatfs_fclose(afatfsFilePtr_t file, afatfsCallback_t callback, void *user);
bool afatfs_fsync(afatfsFilePtr_t file, afatfsFileCallback_t callback, void *user);
bool afatfs_funlink(afatfsFilePtr_t file, afatfsCallback_t callback, void *user);

bool afatfs_feof(afatfsFilePtr_t file);
// Returns 1 when accepted, -1 on rejection; callers may retry BUSY.
int afatfs_fputc(afatfsFilePtr_t file, uint8_t character);
uint32_t afatfs_fwrite(afatfsFilePtr_t file, const uint8_t *buffer, uint32_t len);
uint32_t afatfs_fread(afatfsFilePtr_t file, uint8_t *buffer, uint32_t len);
void afatfs_fprefetch(afatfsFilePtr_t file);
// Pure global status queries. Idle does not imply a cleanly unmounted volume.
bool afatfs_isIdle(void);
// True only after successful afatfs_destroy(false), until the next init/reset.
bool afatfs_canPowerOff(void);
afatfsOperationStatus_e afatfs_fseek(
    afatfsFilePtr_t file, int32_t offset, afatfsSeek_e whence, afatfsFileCallback_t callback, void *user);
bool afatfs_ftell(afatfsFilePtr_t file, uint32_t *position);
bool afatfs_fGetSize(afatfsFilePtr_t file, uint32_t *size);
#ifdef AFATFS_DEBUG
// Pure diagnostic snapshot: an allocation/file-metadata/FAT-cursor operation or journal
// checkpoint is pending. This is a phase indicator, not exclusive CPU time or
// a classification of every cached sector. Does not poll, mutate state or do I/O.
bool afatfs_metadataOperationPending(afatfsFilePtr_t file);

// Stable diagnostic labels, independent of private state-machine enum values.
// Journal phases take precedence when allocation is waiting on a checkpoint.
typedef enum {
    AFATFS_WRITE_PHASE_NONE,
    AFATFS_WRITE_PHASE_FILE_OPERATION,
    AFATFS_WRITE_PHASE_FAT_CURSOR,
    AFATFS_WRITE_PHASE_ALLOC_FIND,
    AFATFS_WRITE_PHASE_ALLOC_BITMAP,
    AFATFS_WRITE_PHASE_ALLOC_CONVERT_CHAIN,
    AFATFS_WRITE_PHASE_ALLOC_ZERO_DIRECTORY,
    AFATFS_WRITE_PHASE_ALLOC_FAT_DURABLE,
    AFATFS_WRITE_PHASE_ALLOC_BITMAP_DURABLE,
    AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT1,
    AFATFS_WRITE_PHASE_ALLOC_NEW_CLUSTER_DURABLE,
    AFATFS_WRITE_PHASE_ALLOC_UPDATE_FAT2,
    AFATFS_WRITE_PHASE_ALLOC_UPDATE_DIRECTORY,
    AFATFS_WRITE_PHASE_ALLOC_COMPLETE,
    AFATFS_WRITE_PHASE_ALLOC_FAILURE,
    AFATFS_WRITE_PHASE_ALLOC_BATCH_FIND,
    AFATFS_WRITE_PHASE_ALLOC_BATCH_LINKS,
    AFATFS_WRITE_PHASE_ALLOC_BATCH_DURABLE,
    AFATFS_WRITE_PHASE_ALLOC_COLLECT,
    AFATFS_WRITE_PHASE_SUPERCLUSTER_SETUP,
    AFATFS_WRITE_PHASE_SUPERCLUSTER_FAT,
    AFATFS_WRITE_PHASE_SUPERCLUSTER_DIRECTORY,
    AFATFS_WRITE_PHASE_JOURNAL_START,
    AFATFS_WRITE_PHASE_JOURNAL_INDEX_READ,
    AFATFS_WRITE_PHASE_JOURNAL_IMAGE_WRITE,
    AFATFS_WRITE_PHASE_JOURNAL_RECORD_WRITE,
    AFATFS_WRITE_PHASE_JOURNAL_RECORD_HEADER,
    AFATFS_WRITE_PHASE_JOURNAL_CAPTURE_DONE,
    AFATFS_WRITE_PHASE_JOURNAL_COMMIT,
    AFATFS_WRITE_PHASE_JOURNAL_ERROR,
    AFATFS_WRITE_PHASE_FIND_BITMAP_SCAN,
    AFATFS_WRITE_PHASE_FIND_CACHE_PRESSURE,
    AFATFS_WRITE_PHASE_FIND_CACHE_FLUSH,
    AFATFS_WRITE_PHASE_FIND_BITMAP_READ,
    AFATFS_WRITE_PHASE_FIND_BITMAP_CHAIN,
    AFATFS_WRITE_PHASE_COUNT
} afatfsWriteDiagnosticPhase_e;
// Pure snapshot; no clock, I/O, counters, state changes or buffer ownership.
uint8_t afatfs_writeDiagnosticPhase(afatfsFilePtr_t file);

// Counters span a pass. The bounded event log is enabled only around the
// measured request; overflow is reported rather than silently overwriting it.
#ifndef AFATFS_FIND_TRACE_EVENT_CAPACITY
#define AFATFS_FIND_TRACE_EVENT_CAPACITY 128
#endif
#if AFATFS_FIND_TRACE_EVENT_CAPACITY < 1 || AFATFS_FIND_TRACE_EVENT_CAPACITY > 65535
#error "AFATFS_FIND_TRACE_EVENT_CAPACITY must fit the 16-bit event counter"
#endif
typedef enum {
    AFATFS_FIND_TRACE_BITMAP_HIT,
    AFATFS_FIND_TRACE_BITMAP_MISS,
    AFATFS_FIND_TRACE_BITMAP_PENDING,
    AFATFS_FIND_TRACE_BITMAP_EVICT,
    AFATFS_FIND_TRACE_WRITE,
    AFATFS_FIND_TRACE_WRITE_COMPLETE,
    AFATFS_FIND_TRACE_WRITE_FAILED,
    AFATFS_FIND_TRACE_WRITE_IN_FLIGHT
} afatfsFindTraceEventType_e;
typedef enum {
    AFATFS_FIND_TRACE_REGION_BITMAP,
    AFATFS_FIND_TRACE_REGION_FAT,
    AFATFS_FIND_TRACE_REGION_HEAP,
    AFATFS_FIND_TRACE_REGION_RESERVED,
    AFATFS_FIND_TRACE_REGION_JOURNAL
} afatfsFindTraceRegion_e;
typedef struct {
    uint32_t sector;
    uint32_t replacement;
    uint32_t count;
    uint8_t type;
    uint8_t kind;
} afatfsFindTraceEvent_t;
#ifndef AFATFS_FIND_TRACE_RANGE_CAPACITY
#define AFATFS_FIND_TRACE_RANGE_CAPACITY 64
#endif
#if AFATFS_FIND_TRACE_RANGE_CAPACITY < 1 || AFATFS_FIND_TRACE_RANGE_CAPACITY > 65535
#error "AFATFS_FIND_TRACE_RANGE_CAPACITY must fit the 16-bit range counter"
#endif
typedef struct {
    uint32_t firstCluster;
    uint32_t lastCluster;
    uint32_t checks;
    uint32_t bitmapSector;
    bool allocated : 1;
} afatfsFindTraceRange_t;
typedef struct {
    uint32_t sector;
    uint32_t accessTimestamp;
    uint32_t writeTimestamp;
    uint8_t state;
    uint8_t retainCount;
    bool locked : 1;
    bool discardable : 1;
    bool bitmap : 1;
} afatfsFindTraceCache_t;
typedef struct {
    uint32_t replacement;
    uint32_t cacheTimer;
    uint32_t writerOffset;
    uint32_t writerCluster;
    uint16_t dirtyEntries;
    uint16_t releasedDirty;
    uint16_t victimIndex;
    uint8_t requestFlags;
    afatfsFindTraceCache_t cache[AFATFS_NUM_CACHE_SECTORS];
    bool flushInProgress : 1;
    bool writerMatched : 1;
    bool writerRead : 1;
    bool writerWrite : 1;
} afatfsFindTraceEviction_t;
typedef struct {
    uint32_t bitmapHits;
    uint32_t bitmapMisses;
    uint32_t bitmapPending;
    uint32_t bitmapEvictions;
    uint32_t findWrites;
    uint32_t findWriteCompletions;
    uint32_t findWriteFailures;
    uint32_t droppedEvents;
    uint32_t previousEvictedSector;
    uint32_t previousReplacementSector;
    uint32_t searchStartCluster;
    uint32_t searchHint;
    uint32_t searchOffset;
    uint32_t searchPreviousCluster;
    uint32_t searchCalls;
    uint32_t searchChecks;
    uint32_t searchFirstCheckedCluster;
    uint32_t searchLastCheckedCluster;
    uint32_t searchMinCluster;
    uint32_t searchMaxCluster;
    uint32_t searchOccupiedChecks;
    uint32_t searchFreeChecks;
    uint32_t searchPending;
    uint32_t searchErrors;
    uint32_t searchFound;
    uint32_t searchBudgetYields;
    uint32_t droppedRangeChecks;
    uint32_t clusterStartSector;
    uint32_t sectorsPerCluster;
    uint16_t eventCount;
    uint16_t rangeCount;
    afatfsFindTraceEvent_t events[AFATFS_FIND_TRACE_EVENT_CAPACITY];
    afatfsFindTraceRange_t ranges[AFATFS_FIND_TRACE_RANGE_CAPACITY];
    afatfsFindTraceEviction_t previousEvictionDetail;
    afatfsFindTraceEviction_t windowLastEvictionDetail;
    bool previousEviction : 1;
    bool windowEviction : 1;
    bool searchRead : 1;
    bool searchWrite : 1;
} afatfsFindTrace_t;
void afatfs_findTraceBegin(void);
void afatfs_findTraceCapture(bool enabled);
const afatfsFindTrace_t *afatfs_findTraceGet(void);
#endif
// Fill caller-owned entry for an open file or directory on FAT and exFAT. IN_PROGRESS: poll and call again with
// the same entry (a long name is assembled across cache misses).
afatfsOperationStatus_e afatfs_fGetFileInfo(afatfsFilePtr_t file, afatfsDirEntry_t *entry);

bool afatfs_mkdir(const char *fileName, afatfsFileCallback_t complete, void *user);
bool afatfs_chdir(afatfsFilePtr_t dirHandle);

void afatfs_findFirst(afatfsFilePtr_t directory, afatfsFinder_t *finder);
afatfsOperationStatus_e afatfs_findNext(afatfsFilePtr_t directory, afatfsFinder_t *finder, afatfsDirEntry_t **dirEntry);
void afatfs_findLast(afatfsFilePtr_t directory);

bool afatfs_flush();
void afatfs_init();
// Call on a detected media-removal/replacement event, serialized with other library calls.
// Cancels backend I/O, invalidates handles and prevents automatic reuse of the old session.
// Reinitialize the backend and call afatfs_init() after reinsertion.
void afatfs_notifyMediaRemoved(void);
bool afatfs_destroy(bool dirty);
void afatfs_poll();

// Reusable cache bytes plus writable tails owned by files accepting buffered writes.
// This aggregate is not a guarantee for a single fwrite; no I/O is performed.
uint32_t afatfs_getFreeBufferSpace();
// Shared reusable cache bytes plus only this file's writable sector tail.
// Open small-write windows remain eligible; other busy, closed or non-writable handles return zero.
uint32_t afatfs_getFileFreeBufferSpace(afatfsFilePtr_t file);
uint32_t afatfs_getContiguousFreeSpace();
bool afatfs_isFull();
bool afatfs_isReadOnly(void);

afatfsFilesystemState_e afatfs_getFilesystemState();
afatfsError_e afatfs_getLastError();
afatfsError_e afatfs_ferror(afatfsFilePtr_t file);
void afatfs_clearerr(afatfsFilePtr_t file);

// New metadata API uses FAT packed date/time values, independent of on-disk entry format.
typedef struct afatfsFileInfo_t {
    char name[FAT_LONG_FILENAME_LENGTH];
    uint32_t size;
    uint32_t validSize;
    uint32_t allocatedSize;
    uint32_t firstCluster;
    uint32_t created;
    uint32_t modified;
    uint32_t accessed;
    uint8_t attributes;
    bool contiguous;
} afatfsFileInfo_t;

typedef struct afatfsDirectoryCursor_t {
    uint32_t firstCluster;
    uint32_t cluster;
    uint32_t clusterIndex;
    uint32_t offset;
    uint32_t clusters;
    uint8_t contiguous;
    uint8_t root16;
    uint8_t ended;
} afatfsDirectoryCursor_t;

// Directory levels afatfs_chdirParent can search below the root on exFAT, which has no ".." entries.
#ifndef AFATFS_CHDIR_PARENT_DEPTH
#define AFATFS_CHDIR_PARENT_DEPTH 8
#endif

// Caller-owned state of afatfs_chdirParent. Zero it before the first call; it is reset on completion.
typedef struct afatfsChdirParent_t {
    afatfsFinder_t finder; // Decodes entries; entry.name ends up holding the parent's name.
    afatfsDirectoryCursor_t cursor;
    afatfsDirectoryCursor_t setStart;
    afatfsDirectoryCursor_t frames[AFATFS_CHDIR_PARENT_DEPTH];
    afatfsFilePtr_t opened;
    uint32_t target;
    uint8_t phase;
    uint8_t depth;
    bool skip : 1;
    bool truncated : 1;
    bool openDone : 1;
} afatfsChdirParent_t;

// Make the parent of the working directory the working directory, on FAT and exFAT; at the root it stays.
// Call again with the same state while it returns IN_PROGRESS, polling in between.
afatfsOperationStatus_e afatfs_chdirParent(afatfsChdirParent_t *state);


#if ASYNCFS_ENABLE_FATFS_API

typedef struct afatfsDirectory_t {
    // Keep this object alive until closedir; fields below are private.
    afatfsDirectoryCursor_t cursor;
    struct afatfsDirectory_t *next;
    const char *pattern;
    afatfsFileInfo_t *output;
    uint32_t generation;
    // FAT LFN and exFAT enumeration share their incremental workspace.
    union {
        struct {
            uint16_t checksum;
            uint16_t expectedChecksum;
            uint16_t nameHash;
            uint8_t remaining;
            uint8_t entryIndex;
            uint8_t nameLength;
            uint8_t nameWritten;
        } exfat;
        afatfsLongNameState_t lfn;
    } nameState;
    // Runtime flags use C99 bool bit-fields; storage order is compiler-specific.
    bool registered : 1;
    bool reading : 1;
} afatfsDirectory_t;

typedef void (*afatfsResultCallback_t)(afatfsError_e result, void *user);
typedef uint32_t (*afatfsForwardCallback_t)(const uint8_t *data, uint32_t size, void *user);

// The minimum holds one directory-entry workspace; the default also gives
// getcwd room for path frames. These are caller-owned bytes, not library RAM.
#define AFATFS_REQUEST_MIN_SCRATCH_SIZE 32
// Private operation slots retain the existing request ABI and field layout.
#define AFATFS_REQUEST_VALUE_SLOTS 16

#ifndef AFATFS_REQUEST_SCRATCH_SIZE
#define AFATFS_REQUEST_SCRATCH_SIZE 256
#endif
#if AFATFS_REQUEST_SCRATCH_SIZE < AFATFS_REQUEST_MIN_SCRATCH_SIZE
#error "AFATFS_REQUEST_SCRATCH_SIZE must be at least 32 bytes."
#endif
// Caller-owned workspace, reusable after complete/callback. No heap or per-file workspace is added.
// Names, buffers and output objects must stay alive until completion. Private fields must not be modified.
typedef struct afatfsRequest_t {
    afatfsError_e result;
    uint32_t transferred;
    afatfsResultCallback_t callback;
    void *user;
    const char *name;
    const char *otherName;
    void *output;
    afatfsFilePtr_t file;
    afatfsFilePtr_t other;
    afatfsForwardCallback_t consumer;
    void *consumerUser;
    uint32_t value[AFATFS_REQUEST_VALUE_SLOTS];
    afatfsFileInfo_t info;
    afatfsDirectory_t directory;
    // Keep scratch after word-aligned members: getcwd stores path frames here.
    uint8_t scratch[AFATFS_REQUEST_SCRATCH_SIZE];
    uint8_t operation;
    uint8_t phase;
    // Bit-fields are read/written by value; their addresses cannot be taken.
    bool complete : 1;
    bool waiting : 1;
    bool checkpoint : 1;
    bool driving : 1;
} afatfsRequest_t;

// Result-bearing alternatives to the legacy file callbacks. Read/write report accepted bytes in transferred.
// Close/sync also accept directory handles returned by open; data I/O/truncate require regular files.
bool afatfs_open(afatfsRequest_t *request, const char *name, const char *mode, afatfsFilePtr_t *file,
    afatfsResultCallback_t callback, void *user);
bool afatfs_close(afatfsRequest_t *request, afatfsFilePtr_t file, afatfsResultCallback_t callback, void *user);
bool afatfs_sync(afatfsRequest_t *request, afatfsFilePtr_t file, afatfsResultCallback_t callback, void *user);
bool afatfs_truncate(afatfsRequest_t *request, afatfsFilePtr_t file, afatfsResultCallback_t callback, void *user);
bool afatfs_read(afatfsRequest_t *request, afatfsFilePtr_t file, uint8_t *buffer, uint32_t size,
    afatfsResultCallback_t callback, void *user);
bool afatfs_write(afatfsRequest_t *request, afatfsFilePtr_t file, const uint8_t *buffer, uint32_t size,
    afatfsResultCallback_t callback, void *user);

typedef struct afatfsVolumeInfo_t {
    char label[FAT_VOLUME_LABEL_BUFFER_SIZE];
    uint32_t serial;
    uint32_t clusterSize;
    uint32_t totalClusters;
    uint32_t freeClusters;
} afatfsVolumeInfo_t;

afatfsOperationStatus_e afatfs_fstat(afatfsFilePtr_t file, afatfsFileInfo_t *info);
bool afatfs_stat(
    afatfsRequest_t *request, const char *name, afatfsFileInfo_t *info, afatfsResultCallback_t callback, void *user);
bool afatfs_opendir(afatfsRequest_t *request, const char *name, afatfsDirectory_t *directory,
    afatfsResultCallback_t callback, void *user);
afatfsOperationStatus_e afatfs_readdir(afatfsDirectory_t *directory, afatfsFileInfo_t *info);
afatfsOperationStatus_e afatfs_closedir(afatfsDirectory_t *directory);
afatfsOperationStatus_e afatfs_rewinddir(afatfsDirectory_t *directory);
bool afatfs_findfirst(afatfsRequest_t *request, afatfsDirectory_t *directory, afatfsFileInfo_t *info, const char *name,
    const char *pattern, afatfsResultCallback_t callback, void *user);
afatfsOperationStatus_e afatfs_findnext(afatfsDirectory_t *directory, afatfsFileInfo_t *info);
bool afatfs_rename(
    afatfsRequest_t *request, const char *oldName, const char *newName, afatfsResultCallback_t callback, void *user);
bool afatfs_unlink(afatfsRequest_t *request, const char *name, afatfsResultCallback_t callback, void *user);
bool afatfs_rmdir(afatfsRequest_t *request, const char *name, afatfsResultCallback_t callback, void *user);
bool afatfs_chmod(afatfsRequest_t *request, const char *name, uint8_t attributes, uint8_t mask,
    afatfsResultCallback_t callback, void *user);
bool afatfs_utime(
    afatfsRequest_t *request, const char *name, uint32_t modified, afatfsResultCallback_t callback, void *user);
bool afatfs_getfree(afatfsRequest_t *request, afatfsVolumeInfo_t *info, afatfsResultCallback_t callback, void *user);
bool afatfs_getlabel(afatfsRequest_t *request, afatfsVolumeInfo_t *info, afatfsResultCallback_t callback, void *user);
bool afatfs_setlabel(afatfsRequest_t *request, const char *label, afatfsResultCallback_t callback, void *user);
bool afatfs_getcwd(
    afatfsRequest_t *request, char *buffer, uint32_t capacity, afatfsResultCallback_t callback, void *user);
afatfsOperationStatus_e afatfs_chdrive(unsigned drive);  // Only logical drive 0 exists.
afatfsOperationStatus_e afatfs_setcp(unsigned codePage); // ASCII: 20127.
bool afatfs_expand(afatfsRequest_t *request, afatfsFilePtr_t file, uint32_t size, bool allocate,
    afatfsResultCallback_t callback, void *user);
bool afatfs_gets(afatfsRequest_t *request, afatfsFilePtr_t file, char *buffer, uint32_t capacity,
    afatfsResultCallback_t callback, void *user);
bool afatfs_puts(
    afatfsRequest_t *request, afatfsFilePtr_t file, const char *text, afatfsResultCallback_t callback, void *user);
bool afatfs_printf(afatfsRequest_t *request, afatfsFilePtr_t file, char *workspace, uint32_t capacity,
    afatfsResultCallback_t callback, void *user, const char *format, ...);
bool afatfs_forward(afatfsRequest_t *request, afatfsFilePtr_t file, afatfsForwardCallback_t consumer,
    void *consumerUser, uint32_t count, afatfsResultCallback_t callback, void *user);
afatfsOperationStatus_e afatfs_rewind(afatfsFilePtr_t file, afatfsFileCallback_t callback, void *user);

typedef struct afatfsFormatOptions_t {
    fatFilesystemType_e type;
    uint32_t startSector;
    uint32_t sectorCount;
    uint32_t sectorsPerCluster; // Power of two; 0 chooses automatically.
    uint32_t serial;
} afatfsFormatOptions_t;
// The formatter exposes four partition slots for both MBR and GPT; GPT GUIDs
// retain their fixed sixteen-byte disk representation.
typedef struct afatfsPartitionOptions_t {
    uint32_t sectorCount;
    uint32_t start[MBR_PRIMARY_PARTITION_COUNT];
    uint32_t length[MBR_PRIMARY_PARTITION_COUNT];
    uint8_t type[MBR_PRIMARY_PARTITION_COUNT]; // MBR types; GPT partitions use Microsoft Basic Data.
    uint8_t diskGuid[GPT_GUID_BYTES];
    bool gpt;
} afatfsPartitionOptions_t;
// Destructive operations require an already unmounted filesystem; only explicit ranges are written.
bool afatfs_mkfs(
    afatfsRequest_t *request, const afatfsFormatOptions_t *options, afatfsResultCallback_t callback, void *user);
bool afatfs_fdisk(
    afatfsRequest_t *request, const afatfsPartitionOptions_t *options, afatfsResultCallback_t callback, void *user);

#endif // ASYNCFS_ENABLE_FATFS_API

#ifdef __cplusplus
}
#endif
