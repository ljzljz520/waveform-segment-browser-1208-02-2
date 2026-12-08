/* Per-segment running statistics and fixed-size display buckets.
 *
 * Raw samples are never retained: each segment keeps only its aggregate
 * (count/min/max/end time) plus SEG_BUCKETS min/max buckets used to draw
 * the waveform overview.  Memory per segment is therefore bounded
 * (~16 KiB) regardless of how many points stream through.
 */
#ifndef WB_STATS_H
#define WB_STATS_H

#include "format.h"

#define SEG_BUCKETS 1024

typedef struct {
    SegHeader hdr;
    uint64_t seen;      /* samples consumed so far */
    double   min, max;  /* valid once seen > 0 */
    int64_t  end_ns;    /* timestamp of last sample seen */
    uint64_t bucket_cap;               /* samples per bucket */
    uint32_t buckets_used;
    double   bmin[SEG_BUCKETS];
    double   bmax[SEG_BUCKETS];
} SegStats;

void segstats_init(SegStats *s, const SegHeader *h);
void segstats_add(SegStats *s, double v);
/* Deep copy (arrays are inline, so plain struct copy suffices). */

/* Query min/max over sample range [i0, i1) (segment-local indices). */
void segstats_range(const SegStats *s, uint64_t i0, uint64_t i1,
                    double *lo, double *hi);

#endif
