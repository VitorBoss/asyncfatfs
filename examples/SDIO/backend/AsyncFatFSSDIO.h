#pragma once
#include "asyncfatfs_config.h"
#include <SDIO.h>
extern "C" {
#include "sdcard.h"
}
#include "AsyncFatFSSDIOBackend.h"
#include "AsyncFatFSSDIOTrace.h"

// One global AsyncFatFS backend. Configure the card before begin(); do not use
// SDIO directly while the filesystem owns it. Call from a single foreground task.
namespace AsyncFatFSSDIO {
bool begin(SDIOClass &card = SDCard, bool mmc = false);
void end();
bool ready();
bool failed();
uint32_t sectorCount();
uint32_t readCount();
uint32_t writeCount();
uint32_t multiReadCount();
uint32_t multiWriteCount();
// CMD25 commands opened; with write streaming, far fewer than multi-block batches.
uint32_t writeStreamCount();
}
