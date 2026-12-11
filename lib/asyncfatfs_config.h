#pragma once

// Define this in your build system to use a user-supplied file for compile-time settings.
// Useful if you want to keep AsyncFatFS as a git submodule without modifying it.
#ifndef AFATFS_EXTERNAL_CONFIG

// === Compile-time settings ===
// For information about these settings, see the documentation in doc/Using_asyncfatfs.md
//#define AFATFS_DEBUG
//#define AFATFS_DEBUG_VERBOSE
//#define AFATFS_USE_INTROSPECTIVE_LOGGING
#define AFATFS_NUM_CACHE_SECTORS 8
#define AFATFS_MAX_OPEN_FILES 3
#define AFATFS_MIN_MULTIPLE_BLOCK_WRITE_COUNT 2
//#define AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT 2 // Requires the optional read-session backend API.
//#define AFATFS_READ_SESSION_QUERY 1 // Optional pure query; avoids rescanning an already accepted read extent.
//#define AFATFS_USE_FREEFILE
//#define ASYNCFS_ENABLE_EXFAT // Optional; the SPI/SDIO examples enable it in their build flags.
// Optional undo/recovery journals for exFAT and FAT32 together; off by default.
//#define AFATFS_ENABLE_JOURNAL
//#define ASYNCFS_ENABLE_LBA64 // Reserved: requires widening the backend and public APIs.
//#define ASYNCFS_ENABLE_LFN
//#define ASYNCFS_ENABLE_FATFS_API 1
// LFN/exFAT only: one shared 256-byte name buffer instead of one per handle. Saves 256 B per handle
// (open files + CWD) minus 256 B, but only one open/mkdir may be pending at a time (others return false).
//#define AFATFS_SHARED_CREATE_NAME
// afatfs_poll() returns right after sdcard_poll() when nothing changed since the last idle pass. Saves CPU with
// fast storage and small writes (exFAT logger, 32-byte records: -4..-12%); costs ~1..4% in other loads. No RAM.
//#define AFATFS_POLL_SKIP_IDLE
#define AFATFS_FREEFILE_LEAVE_CLUSTERS 100
#define AFATFS_FREESPACE_FILENAME "FREESPAC.E"
#define AFATFS_INTROSPEC_LOG_FILENAME "ASYNCFAT.LOG"
#define ENABLE_AFATFS_DMA_CACHE 1
// === End of compile-time settings ===

#else
#include "afatfs_config.h"
#endif

// Optional features opt in explicitly; command-line definitions also work.
#ifdef AFATFS_DISABLE_FAT_JOURNAL
// Compatibility with old no-journal profiles: the unified option disables both.
#undef AFATFS_ENABLE_JOURNAL
#endif
#ifndef ASYNCFS_ENABLE_FATFS_API
#define ASYNCFS_ENABLE_FATFS_API 0
#endif

// Optional asynchronous scatter/gather backend. Cache placement, read-ahead
// and write batching remain owned by the filesystem. Legacy backends opt out.
#ifndef AFATFS_USE_VECTOR_IO
#define AFATFS_USE_VECTOR_IO 0
#endif
#ifndef AFATFS_IO_BATCH_SECTORS
#define AFATFS_IO_BATCH_SECTORS 8
#endif
#if AFATFS_USE_VECTOR_IO && (AFATFS_IO_BATCH_SECTORS < 1 || AFATFS_IO_BATCH_SECTORS > 511)
#error "AFATFS_IO_BATCH_SECTORS must be between 1 and 511."
#endif
// Journal: metadata-page updates one undo epoch may cover before it is committed. Larger values remove most
// journal writes from a long append (each commit plus the next epoch costs 3-4 writes), but a power cut rolls the
// volume back to the last commit: data appended since then is lost. fsync/fclose/afatfs_flush and
// afatfs_isIdle()/afatfs_canPowerOff() still commit before reporting. 1 commits at every quiescent point (the
// original behavior, smallest loss on a power cut).
#ifndef AFATFS_JOURNAL_COMMIT_INTERVAL
#define AFATFS_JOURNAL_COMMIT_INTERVAL 64
#endif
#if AFATFS_JOURNAL_COMMIT_INTERVAL < 1 || AFATFS_JOURNAL_COMMIT_INTERVAL > 65535
#error "AFATFS_JOURNAL_COMMIT_INTERVAL must be between 1 and 65535."
#endif
// Journal: record targets of the open epoch kept in RAM (4 bytes each). A metadata page captured again after
// leaving the cache is matched here instead of reading its undo record back from the card. 0 reads every
// record back, as before (which also re-validates them at runtime).
#ifndef AFATFS_JOURNAL_RAM_RECORDS
#define AFATFS_JOURNAL_RAM_RECORDS 8
#endif
#if AFATFS_JOURNAL_RAM_RECORDS < 0 || AFATFS_JOURNAL_RAM_RECORDS > 255
#error "AFATFS_JOURNAL_RAM_RECORDS must be between 0 and 255."
#endif
// Optional per-direction limits, each at most AFATFS_IO_BATCH_SECTORS (the
// backend's capacity). Large reads amortize the per-command cost; a write batch
// smaller than the cache lets the application refill it while a batch transfers.
#ifndef AFATFS_READ_BATCH_SECTORS
#define AFATFS_READ_BATCH_SECTORS AFATFS_IO_BATCH_SECTORS
#endif
#ifndef AFATFS_WRITE_BATCH_SECTORS
#define AFATFS_WRITE_BATCH_SECTORS AFATFS_IO_BATCH_SECTORS
#endif
#if AFATFS_USE_VECTOR_IO && (AFATFS_READ_BATCH_SECTORS < 1 || AFATFS_READ_BATCH_SECTORS > AFATFS_IO_BATCH_SECTORS)
#error "AFATFS_READ_BATCH_SECTORS must be between 1 and AFATFS_IO_BATCH_SECTORS."
#endif
#if AFATFS_USE_VECTOR_IO && (AFATFS_WRITE_BATCH_SECTORS < 1 || AFATFS_WRITE_BATCH_SECTORS > AFATFS_IO_BATCH_SECTORS)
#error "AFATFS_WRITE_BATCH_SECTORS must be between 1 and AFATFS_IO_BATCH_SECTORS."
#endif
#define AFATFS_CACHE_IO_WINDOW ((AFATFS_IO_BATCH_SECTORS < AFATFS_NUM_CACHE_SECTORS) ? \
    AFATFS_IO_BATCH_SECTORS : AFATFS_NUM_CACHE_SECTORS)
#define AFATFS_CACHE_READ_WINDOW ((AFATFS_READ_BATCH_SECTORS < AFATFS_NUM_CACHE_SECTORS) ? \
    AFATFS_READ_BATCH_SECTORS : AFATFS_NUM_CACHE_SECTORS)
#define AFATFS_CACHE_WRITE_WINDOW ((AFATFS_WRITE_BATCH_SECTORS < AFATFS_NUM_CACHE_SECTORS) ? \
    AFATFS_WRITE_BATCH_SECTORS : AFATFS_NUM_CACHE_SECTORS)

// Backend-required alignment of the existing cache/scratch buffers, in bytes.
// Cortex-M7 DMA cache maintenance requires whole 32-byte cache lines.
#ifndef AFATFS_CACHE_ALIGNMENT
#define AFATFS_CACHE_ALIGNMENT 4
#endif
#if AFATFS_CACHE_ALIGNMENT < 4 || (AFATFS_CACHE_ALIGNMENT & (AFATFS_CACHE_ALIGNMENT - 1))
#error "AFATFS_CACHE_ALIGNMENT must be a power of two of at least four bytes."
#endif

// Fixed implementation bounds, separate from the selected batch/window sizes.
// Larger requested batches would change the validated cache/persistence profile.
// A small-write collection must fit inside one 128-entry FAT32 sector.
#define AFATFS_MAX_REQUESTED_BATCH_CLUSTERS 8
#define AFATFS_MAX_SMALL_WRITE_WINDOW_CLUSTERS 128
// A one-block session is not multiblock I/O; retain the existing rejection.
#define AFATFS_MIN_READ_SESSION_BLOCKS 2

// Native FAT32: batch only clusters covered by the current write request.
// One disables batching; dirty-volume recovery remains available for previous sessions.
#ifndef AFATFS_REQUESTED_BATCH_CLUSTERS
#define AFATFS_REQUESTED_BATCH_CLUSTERS 8
#endif
#if AFATFS_REQUESTED_BATCH_CLUSTERS < 1 || AFATFS_REQUESTED_BATCH_CLUSTERS > AFATFS_MAX_REQUESTED_BATCH_CLUSTERS
#error "AFATFS_REQUESTED_BATCH_CLUSTERS must be between 1 and 8."
#endif

// Accumulate only clusters demanded by arriving small writes; zero keeps the legacy path.
#ifndef AFATFS_SMALL_WRITE_WINDOW_CLUSTERS
#define AFATFS_SMALL_WRITE_WINDOW_CLUSTERS 16
#endif
#if AFATFS_SMALL_WRITE_WINDOW_CLUSTERS < 0 ||                                                                          \
    AFATFS_SMALL_WRITE_WINDOW_CLUSTERS > AFATFS_MAX_SMALL_WRITE_WINDOW_CLUSTERS
#error "AFATFS_SMALL_WRITE_WINDOW_CLUSTERS must be between 0 and 128."
#endif

// Allocate up to this many free clusters at once for a regular file; close returns the unused tail. One keeps the
// original one-cluster-per-allocation path. FAT32 (clusters of more than one sector): the run, all in one FAT
// sector, is linked with a single FAT write; the directory size still advances one cluster at a time. Costs 8 bytes
// per file handle. exFAT (contiguous files): the run, all in one bitmap sector, costs one bitmap write and one
// directory update; after a power cut the file can show up to one run of zeros past its data (was one cluster).
#ifndef AFATFS_PREALLOC_CLUSTERS
#define AFATFS_PREALLOC_CLUSTERS 16
#endif
#if AFATFS_PREALLOC_CLUSTERS < 1 || AFATFS_PREALLOC_CLUSTERS > 128
#error "AFATFS_PREALLOC_CLUSTERS must be between 1 and 128."
#endif

#if defined(AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT) &&                                                                   \
    AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT < AFATFS_MIN_READ_SESSION_BLOCKS
#error "AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT must be at least 2."
#endif

#ifndef AFATFS_READ_SESSION_QUERY
#define AFATFS_READ_SESSION_QUERY 0
#endif
#if AFATFS_READ_SESSION_QUERY && !defined(AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT)
#error "AFATFS_READ_SESSION_QUERY requires AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT."
#endif
