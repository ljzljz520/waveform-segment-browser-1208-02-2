/* Live over-limit alarm engine: pure logic, headless-testable.
 *
 * A bell fires only after ALARM_TRIP_COUNT consecutive samples on the
 * watched channel exceed the limit.  The streak may span several
 * transmissions (segments) and still counts as one event; any sample at
 * or below the limit breaks it (a brief dip resets the count).
 *
 * Retransmitted segments replay an already-seen transmission (the same
 * record start timestamp, or a repeated ordinal within it) and are
 * ignored outright, so a re-sent tail can never ring a second time.
 * Live mode emits a receipt and sounds the bell (ev->live = 1);
 * rehearsal mode replays an old record with identical detection but
 * suppresses the bell (ev->live = 0).
 */
#ifndef WB_ALARM_H
#define WB_ALARM_H

#include <stdint.h>
#include <stddef.h>
#include "stats.h"

#define ALARM_TRIP_COUNT 3

typedef struct {
    unsigned id;            /* 1-based receipt number */
    uint16_t channel;
    double   limit;
    uint64_t third_global;  /* global ordinal of the 3rd over-limit sample */
    int64_t  third_ns;      /* timestamp of the 3rd sample */
    double   third_value;
    uint64_t start_global;  /* ordinal of the 1st sample of the streak */
    int      transmissions; /* distinct segments the three points came from */
    int      live;          /* 1 = audible live bell, 0 = silent rehearsal */
} AlarmEvent;

/* ev == NULL means an operator audition: ring the bell, no receipt. */
typedef void (*AlarmFn)(void *ctx, const AlarmEvent *ev);

typedef struct {
    int      armed;
    uint16_t channel;
    double   limit;
    int      live;
    unsigned next_id;
    size_t   events;
    AlarmFn  on_event;
    void    *ctx;

    int      have_wm;
    int64_t  wm_seg_start; /* start timestamp of newest transmission */
    uint64_t wm_local;     /* newest ordinal within that transmission */
    int     run;           /* length of the current over-limit streak */
    uint64_t start_global;
    uint64_t pt_g[ALARM_TRIP_COUNT];
    int64_t  pt_seg_start[ALARM_TRIP_COUNT];
} AlarmEngine;

void alarm_init(AlarmEngine *e);
/* (Re)configure the watched channel/limit and arm with a fresh state. */
void alarm_config(AlarmEngine *e, uint16_t channel, double limit, int live);
void alarm_disarm(AlarmEngine *e);

/* One sample from the stream.  local_idx is its ordinal inside the
 * transmission (each transmission restarts numbering at 0); global_idx
 * is the stream-wide ordinal used only on the receipt; seg_start_ns is
 * the record's start timestamp and identifies the transmission. */
void alarm_feed(AlarmEngine *e, uint16_t channel, double value,
                int64_t ts_ns, uint64_t global_idx, int64_t seg_start_ns,
                uint64_t local_idx);

/* Operator bell audition: invokes on_event with a NULL event. */
void alarm_audition(AlarmEngine *e);

/* Adapter for Parser.on_sample (engine passed as the parser callback ctx). */
void alarm_parser_sample(void *ctx, const SegStats *seg, double v,
                         uint64_t global_idx, uint64_t seg_seq);

#endif
