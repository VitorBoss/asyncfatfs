#include "../../config_common.h"
#define ASYNCFS_ENABLE_EXFAT
// Recovery fixture: explicitly enable the optional journals.
#ifndef AFATFS_ENABLE_JOURNAL
#define AFATFS_ENABLE_JOURNAL
#endif
// Long journal epochs: commit only on demand (sync, close, flush, idle/power-off queries) or at the interval.
#define AFATFS_JOURNAL_COMMIT_INTERVAL 1000
#define AFATFS_JOURNAL_RAM_RECORDS 1
