#ifndef WB_UTIL_H
#define WB_UTIL_H

#include <stdint.h>

/* VmRSS of this process in KiB, or -1 on error. */
long rss_self_kib(void);

/* Format ns-since-epoch as "YYYY-MM-DDTHH:MM:SS.nnnnnnnnnZ". */
void fmt_ns(int64_t ns, char out[40]);

#endif
