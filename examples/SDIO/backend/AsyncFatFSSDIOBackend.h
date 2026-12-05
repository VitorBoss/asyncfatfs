#pragma once

#include "asyncfatfs_config.h"
#ifndef ASYNCFATFS_SDIO_MAX_BLOCKS
#define ASYNCFATFS_SDIO_MAX_BLOCKS AFATFS_IO_BATCH_SECTORS
#endif
#if AFATFS_USE_VECTOR_IO && AFATFS_IO_BATCH_SECTORS > ASYNCFATFS_SDIO_MAX_BLOCKS
#error "Filesystem batch exceeds the SDIO DMA descriptor capacity."
#endif

#ifdef __cplusplus
extern "C" {
#endif
// The filesystem owns cache placement and batching. This backend implements
// the asynchronous vector-I/O buffer contract declared by AsyncFatFS.
#include "sdcard.h"
#ifdef __cplusplus
}
#endif
