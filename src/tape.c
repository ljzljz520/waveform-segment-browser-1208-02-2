#include "tape.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_tape[2 * HEADER_LEN + (TAPE_A_COUNT + TAPE_B_COUNT) * 8];
static int     g_built;

static double collision_value(void)
{
    return f64_from_le((const uint8_t *)SEGMENT_ID);
}

double tape_sample(int seg, uint64_t i)
{
    if (seg == 0) {
        if (i == TAPE_A_COUNT - 1) return collision_value();
        return 2.5 * sin((double)i * 0.017) + 0.001 * (double)i;
    }
    return -1.25 * cos((double)i * 0.031) - 0.5;
}

static void seg_header(int seg, SegHeader *h)
{
    h->version = FORMAT_VERSION;
    h->fmt = SAMPLE_FMT_F64LE;
    h->channel = TAPE_CHANNEL;
    h->period_ns = TAPE_PERIOD_NS;
    if (seg == 0) {
        h->count = TAPE_A_COUNT;
        h->start_ns = TAPE_A_START_NS;
    } else {
        h->count = TAPE_B_COUNT;
        h->start_ns = TAPE_A_START_NS + TAPE_A_COUNT * (int64_t)TAPE_PERIOD_NS;
    }
}

static void build(void)
{
    uint8_t *p = g_tape;
    for (int seg = 0; seg < 2; seg++) {
        SegHeader h;
        seg_header(seg, &h);
        header_encode(p, &h);
        p += HEADER_LEN;
        uint64_t n = h.count;
        for (uint64_t i = 0; i < n; i++) {
            f64_to_le(p, tape_sample(seg, i));
            p += 8;
        }
    }
    g_built = 1;
}

const uint8_t *tape_bytes(size_t *len)
{
    if (!g_built) build();
    *len = sizeof(g_tape);
    return g_tape;
}

size_t tape_collision_offset(void)
{
    return HEADER_LEN + (TAPE_A_COUNT - 1) * 8;
}

size_t tape_b_header_offset(void)
{
    return HEADER_LEN + TAPE_A_COUNT * 8;
}

void tape_expected(int seg, SegStats *out)
{
    SegHeader h;
    seg_header(seg, &h);
    segstats_init(out, &h);
    for (uint64_t i = 0; i < h.count; i++)
        segstats_add(out, tape_sample(seg, i));
}
