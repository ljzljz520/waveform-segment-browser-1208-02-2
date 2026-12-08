/* Incremental stream parser.
 *
 * A pure state machine over bytes: feed() accepts arbitrarily chunked
 * input (whole tapes, two rejoined halves, or one byte at a time) and
 * produces identical results.  Framing is length-prefixed, so payload
 * bytes equal to SEGMENT_ID are consumed as data, never as a header.
 */
#ifndef WB_PARSER_H
#define WB_PARSER_H

#include "stats.h"

typedef enum { P_HDR, P_PAYLOAD } PState;

typedef struct {
    PState  state;
    uint8_t hbuf[HEADER_LEN];
    size_t  hlen;
    uint8_t sbuf[8];
    size_t  slen;
    uint64_t payload_left;   /* payload bytes remaining in current segment */
    SegStats cur;            /* stats of the segment being consumed */
    int      in_segment;

    /* Called when a header has been decoded (cur initialized). */
    void (*on_segment_begin)(void *ctx, const SegStats *seg);
    /* Called when the last sample of a segment has been consumed. */
    void (*on_segment_end)(void *ctx, const SegStats *seg);
    /* Called once per consumed sample (may be NULL). seg_seq is the
     * 0-based transmission number; global_idx the ordinal in the stream. */
    void (*on_sample)(void *ctx, const SegStats *seg, double value,
                      uint64_t global_idx, uint64_t seg_seq);
    void *ctx;

    uint64_t total_samples;
    uint64_t total_segments;
} Parser;

void parser_init(Parser *p);
/* Returns 0 on success, -1 on stream desync (bad header). */
int  parser_feed(Parser *p, const uint8_t *data, size_t n);

#endif
