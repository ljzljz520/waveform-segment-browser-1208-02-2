/* Record format: byte stream of adjacent segments.
 *
 * Segment = 36-byte header + payload of count f64le samples.
 * Framing is length-prefixed: the segment identifier is only meaningful
 * at a header boundary, never scanned for inside the stream.  Payload
 * bytes may therefore collide with the identifier without desync.
 *
 * Header layout (all little-endian):
 *   0..8   identifier SEGMENT_ID
 *   8      version (1)
 *   9      sample format (0 = f64le)
 *   10..12 channel (u16)
 *   12..20 sample count (u64)
 *   20..28 start time, ns since epoch (i64), timestamp of first sample
 *   28..36 sample period, ns (u64)
 */
#ifndef WB_FORMAT_H
#define WB_FORMAT_H

#include <stdint.h>
#include <stddef.h>

#define SEGMENT_ID "WBSEGM01"
#define SEGMENT_ID_LEN 8
#define HEADER_LEN 36
#define FORMAT_VERSION 1
#define SAMPLE_FMT_F64LE 0

typedef struct {
    uint8_t  version;
    uint8_t  fmt;
    uint16_t channel;
    uint64_t count;
    int64_t  start_ns;
    uint64_t period_ns;
} SegHeader;

void header_encode(uint8_t out[HEADER_LEN], const SegHeader *h);
/* 0 on success, -1 if identifier/version/format mismatch. */
int  header_decode(const uint8_t in[HEADER_LEN], SegHeader *h);

uint64_t u64_to_le(uint8_t out[8], uint64_t v);
uint64_t u64_from_le(const uint8_t in[8]);
double   f64_from_le(const uint8_t in[8]);
void     f64_to_le(uint8_t out[8], double v);

/* End time of a segment: timestamp of its last sample. */
int64_t  seg_end_ns(const SegHeader *h);

#endif
