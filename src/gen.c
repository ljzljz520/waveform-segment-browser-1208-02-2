#include "gen.h"
#include <math.h>

size_t gen_segment(uint8_t *out, uint64_t seg_idx, uint16_t channel,
                   uint64_t count, int64_t start_ns, uint64_t period_ns)
{
    SegHeader h = {
        .version = FORMAT_VERSION,
        .fmt = SAMPLE_FMT_F64LE,
        .channel = channel,
        .count = count,
        .start_ns = start_ns,
        .period_ns = period_ns,
    };
    header_encode(out, &h);
    uint8_t *p = out + HEADER_LEN;
    double amp = 1.0 + (double)(seg_idx % 7);
    for (uint64_t i = 0; i < count; i++) {
        double v = amp * sin((double)i * 0.001) + 0.25 * cos((double)i * 0.01);
        f64_to_le(p, v);
        p += 8;
    }
    return (size_t)(p - out);
}
