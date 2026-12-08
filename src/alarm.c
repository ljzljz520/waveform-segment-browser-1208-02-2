#include "alarm.h"
#include <string.h>

void alarm_init(AlarmEngine *e)
{
    memset(e, 0, sizeof(*e));
    e->limit = 1.0;
}

void alarm_config(AlarmEngine *e, uint16_t channel, double limit, int live)
{
    AlarmFn fn = e->on_event;
    void *ctx = e->ctx;
    memset(e, 0, sizeof(*e));
    e->on_event = fn;
    e->ctx = ctx;
    e->armed = 1;
    e->channel = channel;
    e->limit = limit;
    e->live = live;
}

void alarm_disarm(AlarmEngine *e)
{
    e->armed = 0;
    e->run = 0;
    e->have_wm = 0;
}

void alarm_audition(AlarmEngine *e)
{
    if (e->on_event) e->on_event(e->ctx, NULL);
}

void alarm_feed(AlarmEngine *e, uint16_t channel, double value,
                int64_t ts_ns, uint64_t global_idx, int64_t seg_start_ns,
                uint64_t local_idx)
{
    if (!e->armed) return;

    /* Retransmission guard keyed on the record's own transmission
     * identity (its start timestamp): a re-sent segment carries the same
     * start_ns as one already seen, while a genuinely new transmission
     * advances it. Within one transmission a repeated local ordinal is a
     * duplicate. Either case is ignored for every channel, so interleaved
     * samples still advance the watermark but a replayed tail can neither
     * extend a streak nor ring a second time. */
    int new_seg = !e->have_wm || seg_start_ns != e->wm_seg_start;
    if (e->have_wm && seg_start_ns < e->wm_seg_start) return;  /* old replay */
    if (new_seg) {
        e->wm_seg_start = seg_start_ns;
        e->have_wm = 1;
        e->wm_local = local_idx;
    } else if (local_idx <= e->wm_local) {
        return;                          /* duplicate inside a transmission */
    } else {
        e->wm_local = local_idx;
    }

    if (channel != e->channel) return;

    /* Any sample at or below the limit, including NaN, breaks the run. */
    if (!(value > e->limit)) {
        e->run = 0;
        return;
    }

    if (e->run == 0) e->start_global = global_idx;
    /* retain the first three points of the current streak; they locate
     * the receipt and identify the transmissions it spans */
    if (e->run < ALARM_TRIP_COUNT) {
        e->pt_g[e->run] = global_idx;
        e->pt_seg_start[e->run] = seg_start_ns;
    }
    e->run++;
    if (e->run < ALARM_TRIP_COUNT) return;
    if (e->run > ALARM_TRIP_COUNT) return;   /* already rang for this run */

    AlarmEvent ev;
    ev.id = ++e->next_id;
    ev.channel = e->channel;
    ev.limit = e->limit;
    ev.third_global = global_idx;
    ev.third_ns = ts_ns;
    ev.third_value = value;
    ev.start_global = e->start_global;
    ev.live = e->live;
    ev.transmissions = 1;
    for (int i = 0; i < ALARM_TRIP_COUNT - 1; i++) {
        int distinct = 1;
        for (int j = i + 1; j < ALARM_TRIP_COUNT; j++)
            if (e->pt_seg_start[i] == e->pt_seg_start[j]) { distinct = 0; break; }
        if (distinct) ev.transmissions++;
    }
    e->events++;
    if (e->on_event) e->on_event(e->ctx, &ev);
}

void alarm_parser_sample(void *ctx, const SegStats *seg, double v,
                         uint64_t global_idx, uint64_t seg_seq)
{
    (void)seg_seq;
    AlarmEngine *e = ctx;
    uint64_t local = seg->seen - 1;
    int64_t ts_ns = seg->hdr.start_ns +
                    (int64_t)(local * seg->hdr.period_ns);
    alarm_feed(e, seg->hdr.channel, v, ts_ns, global_idx,
               seg->hdr.start_ns, local);
}
