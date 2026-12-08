#include "format.h"
#include <string.h>

uint64_t u64_to_le(uint8_t out[8], uint64_t v)
{
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(v >> (8 * i));
    return v;
}

uint64_t u64_from_le(const uint8_t in[8])
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | in[i];
    return v;
}

double f64_from_le(const uint8_t in[8])
{
    uint64_t bits = u64_from_le(in);
    double d;
    memcpy(&d, &bits, 8);
    return d;
}

void f64_to_le(uint8_t out[8], double v)
{
    uint64_t bits;
    memcpy(&bits, &v, 8);
    u64_to_le(out, bits);
}

void header_encode(uint8_t out[HEADER_LEN], const SegHeader *h)
{
    memcpy(out, SEGMENT_ID, SEGMENT_ID_LEN);
    out[8] = h->version;
    out[9] = h->fmt;
    out[10] = (uint8_t)(h->channel & 0xff);
    out[11] = (uint8_t)(h->channel >> 8);
    u64_to_le(out + 12, h->count);
    u64_to_le(out + 20, (uint64_t)h->start_ns);
    u64_to_le(out + 28, h->period_ns);
}

int header_decode(const uint8_t in[HEADER_LEN], SegHeader *h)
{
    if (memcmp(in, SEGMENT_ID, SEGMENT_ID_LEN) != 0) return -1;
    h->version = in[8];
    h->fmt = in[9];
    if (h->version != FORMAT_VERSION) return -1;
    if (h->fmt != SAMPLE_FMT_F64LE) return -1;
    h->channel = (uint16_t)(in[10] | ((uint16_t)in[11] << 8));
    h->count = u64_from_le(in + 12);
    h->start_ns = (int64_t)u64_from_le(in + 20);
    h->period_ns = u64_from_le(in + 28);
    return 0;
}

int64_t seg_end_ns(const SegHeader *h)
{
    if (h->count == 0) return h->start_ns;
    return h->start_ns + (int64_t)((h->count - 1) * h->period_ns);
}
