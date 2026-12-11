#include "../../config_common.h"
#define ASYNCFS_ENABLE_EXFAT
// Recovery fixture: explicitly enable the optional journals.
#ifndef AFATFS_ENABLE_JOURNAL
#define AFATFS_ENABLE_JOURNAL
#endif
// Journal records are read back at runtime (no RAM copy of their targets).
#define AFATFS_JOURNAL_RAM_RECORDS 0
