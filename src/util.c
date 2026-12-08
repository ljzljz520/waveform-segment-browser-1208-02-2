#include "util.h"
#include <stdio.h>
#include <string.h>

long rss_self_kib(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return -1;
    char line[256];
    long v = -1;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            sscanf(line + 6, "%ld", &v);
            break;
        }
    }
    fclose(f);
    return v;
}

void fmt_ns(int64_t ns, char out[40])
{
    int64_t sec = ns / 1000000000LL;
    long rem = (long)(ns % 1000000000LL);
    if (rem < 0) { rem += 1000000000L; sec -= 1; }
    int64_t days = sec / 86400;
    long tod = (long)(sec % 86400);
    if (tod < 0) { tod += 86400; days -= 1; }

    /* civil calendar from day count (Howard Hinnant's algorithm) */
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);

    snprintf(out, 40, "%04lld-%02lld-%02lldT%02ld:%02ld:%02ld.%09ldZ",
             (long long)y, (long long)m, (long long)d,
             tod / 3600, (tod / 60) % 60, tod % 60, rem);
}
