/* Synthetic segment-stream generator shared by `source` and `perf`. */
#ifndef WB_GEN_H
#define WB_GEN_H

#include "format.h"

/* Serialize one segment: header + count f64le samples.
 * out must have room for HEADER_LEN + count*8 bytes.
 * Returns total byte length. */
size_t gen_segment(uint8_t *out, uint64_t seg_idx, uint16_t channel,
                   uint64_t count, int64_t start_ns, uint64_t period_ns);

#endif
