/* Built-in dual-segment calibrated test tape.
 *
 * Two adjacent segments on one channel.  The last sample of segment A
 * is the f64 whose little-endian bytes equal SEGMENT_ID, i.e. the byte
 * stream contains ...[WBSEGM01 as sample][WBSEGM01 as segment B id]...
 * back to back.  A length-prefixed parser is immune; a delimiter-scanning
 * parser would lock onto the sample and desync.
 */
#ifndef WB_TAPE_H
#define WB_TAPE_H

#include "stats.h"

#define TAPE_CHANNEL 3
#define TAPE_A_COUNT 341
#define TAPE_B_COUNT 233
#define TAPE_A_START_NS 1735689600000000000LL /* 2025-01-01T00:00:00Z */
#define TAPE_PERIOD_NS 25000                  /* 40 kHz */

/* Serialized tape bytes (built once, statically kept). */
const uint8_t *tape_bytes(size_t *len);

/* Byte offset of segment A's last sample (its bytes equal SEGMENT_ID),
 * and of segment B's header. */
size_t tape_collision_offset(void);
size_t tape_b_header_offset(void);

/* Logical sample value of segment `seg` (0 or 1) at index `i`. */
double tape_sample(int seg, uint64_t i);

/* Calibrated readings of the original record, recomputed directly from
 * the logical samples (not via the parser). */
void   tape_expected(int seg, SegStats *out);

#endif
