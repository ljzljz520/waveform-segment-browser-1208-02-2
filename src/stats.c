#include "stats.h"
#include <math.h>

void segstats_init(SegStats *s, const SegHeader *h)
{
    s->hdr = *h;
    s->seen = 0;
    s->min = INFINITY;
    s->max = -INFINITY;
    s->end_ns = h->start_ns;
    uint64_t cap = (h->count + SEG_BUCKETS - 1) / SEG_BUCKETS;
    s->bucket_cap = cap ? cap : 1;
    s->buckets_used = 0;
    for (int i = 0; i < SEG_BUCKETS; i++) {
        s->bmin[i] = INFINITY;
        s->bmax[i] = -INFINITY;
    }
}

void segstats_add(SegStats *s, double v)
{
    uint64_t idx = s->seen;
    if (v < s->min) s->min = v;
    if (v > s->max) s->max = v;
    s->end_ns = s->hdr.start_ns + (int64_t)(idx * s->hdr.period_ns);
    uint64_t b = idx / s->bucket_cap;
    if (b >= SEG_BUCKETS) b = SEG_BUCKETS - 1;
    if (v < s->bmin[b]) s->bmin[b] = v;
    if (v > s->bmax[b]) s->bmax[b] = v;
    if ((uint32_t)(b + 1) > s->buckets_used) s->buckets_used = (uint32_t)(b + 1);
    s->seen = idx + 1;
}

void segstats_range(const SegStats *s, uint64_t i0, uint64_t i1,
                    double *lo, double *hi)
{
    if (i1 > s->seen) i1 = s->seen;
    if (i0 >= i1) { *lo = 1.0; *hi = -1.0; return; }
    uint64_t b0 = i0 / s->bucket_cap;
    uint64_t b1 = (i1 - 1) / s->bucket_cap;
    if (b1 >= SEG_BUCKETS) b1 = SEG_BUCKETS - 1;
    double l = INFINITY, h = -INFINITY;
    for (uint64_t b = b0; b <= b1; b++) {
        if (s->bmin[b] < l) l = s->bmin[b];
        if (s->bmax[b] > h) h = s->bmax[b];
    }
    *lo = l;
    *hi = h;
}
