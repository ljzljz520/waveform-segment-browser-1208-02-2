#include "parser.h"
#include <string.h>

void parser_init(Parser *p)
{
    memset(p, 0, sizeof(*p));
    p->state = P_HDR;
}

static int consume_byte(Parser *p, uint8_t b)
{
    if (p->state == P_HDR) {
        p->hbuf[p->hlen++] = b;
        if (p->hlen < HEADER_LEN) return 0;
        SegHeader h;
        if (header_decode(p->hbuf, &h) != 0) return -1;
        segstats_init(&p->cur, &h);
        p->in_segment = 1;
        if (p->on_segment_begin) p->on_segment_begin(p->ctx, &p->cur);
        p->hlen = 0;
        p->payload_left = h.count * 8;
        p->state = P_PAYLOAD;
        if (p->payload_left == 0) { /* empty segment: ends immediately */
            p->total_segments++;
            if (p->on_segment_end) p->on_segment_end(p->ctx, &p->cur);
            p->in_segment = 0;
            p->state = P_HDR;
        }
        return 0;
    }

    p->sbuf[p->slen++] = b;
    p->payload_left--;
    if (p->slen < 8) return 0;
    double v = f64_from_le(p->sbuf);
    p->slen = 0;
    segstats_add(&p->cur, v);
    if (p->on_sample)
        p->on_sample(p->ctx, &p->cur, v, p->total_samples, p->total_segments);
    p->total_samples++;
    if (p->payload_left == 0) {
        p->total_segments++;
        if (p->on_segment_end) p->on_segment_end(p->ctx, &p->cur);
        p->in_segment = 0;
        p->state = P_HDR;
    }
    return 0;
}

int parser_feed(Parser *p, const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (consume_byte(p, data[i]) != 0)
            return -1;
    return 0;
}
