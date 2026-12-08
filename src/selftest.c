/* Correctness suite: `wavebrowse selftest`.
 *
 *  - header codec roundtrip
 *  - built-in tape collision property (A's last sample bytes == B's id)
 *  - calibrated readings of both segments
 *  - rejoin at every possible single breakpoint, plus byte-by-byte feed:
 *    both segments' readings must match the calibrated original tape
 *  - browser model: junction readout, navigation, segment-wise playback
 *  - desync detection
 */
#include "alarm.h"
#include "app.h"
#include "parser.h"
#include "tape.h"
#include "util.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
        failures++; \
    } \
} while (0)

typedef struct {
    SegStats segs[8];
    int n;
} Collector;

static void on_end(void *ctx, const SegStats *s)
{
    Collector *c = ctx;
    if (c->n < 8) c->segs[c->n++] = *s;
}

static int parse_chunks(const uint8_t *a, size_t na,
                        const uint8_t *b, size_t nb, Collector *out)
{
    Parser p;
    Collector c = { .n = 0 };
    parser_init(&p);
    p.on_segment_end = on_end;
    p.ctx = &c;
    if (parser_feed(&p, a, na) != 0) return -1;
    if (b && parser_feed(&p, b, nb) != 0) return -1;
    *out = c;
    return 0;
}

static int seg_equal(const SegStats *x, const SegStats *y)
{
    return x->seen == y->seen &&
           x->hdr.channel == y->hdr.channel &&
           x->hdr.start_ns == y->hdr.start_ns &&
           x->hdr.period_ns == y->hdr.period_ns &&
           memcmp(&x->min, &y->min, 8) == 0 &&
           memcmp(&x->max, &y->max, 8) == 0 &&
           x->end_ns == y->end_ns;
}

static void check_readings(const Collector *c, const char *what)
{
    SegStats exp[2];
    tape_expected(0, &exp[0]);
    tape_expected(1, &exp[1]);
    CHECK(c->n == 2, "%s: expected 2 segments, got %d", what, c->n);
    if (c->n != 2) return;
    for (int i = 0; i < 2; i++) {
        const SegStats *g = &c->segs[i];
        CHECK(seg_equal(g, &exp[i]),
              "%s: 段%d 读数不符 (点数 %llu/%llu 最小 %.17g/%.17g 最大 %.17g/%.17g 结束 %lld/%lld)",
              what, i,
              (unsigned long long)g->seen, (unsigned long long)exp[i].seen,
              g->min, exp[i].min, g->max, exp[i].max,
              (long long)g->end_ns, (long long)exp[i].end_ns);
    }
}

static void test_header_roundtrip(void)
{
    SegHeader h = { FORMAT_VERSION, SAMPLE_FMT_F64LE, 3, 341,
                    TAPE_A_START_NS, TAPE_PERIOD_NS };
    uint8_t buf[HEADER_LEN];
    SegHeader d;
    header_encode(buf, &h);
    CHECK(header_decode(buf, &d) == 0, "header decode failed");
    CHECK(h.version == d.version && h.fmt == d.fmt && h.channel == d.channel &&
          h.count == d.count && h.start_ns == d.start_ns &&
          h.period_ns == d.period_ns, "header roundtrip mismatch");
    CHECK(seg_end_ns(&h) == h.start_ns + (int64_t)(340 * TAPE_PERIOD_NS),
          "seg_end_ns wrong");
}

static void test_collision_property(void)
{
    size_t len;
    const uint8_t *t = tape_bytes(&len);
    size_t coll = tape_collision_offset();
    size_t bhdr = tape_b_header_offset();
    CHECK(coll + 8 == bhdr, "collision sample must immediately precede B header");
    CHECK(memcmp(t + coll, SEGMENT_ID, 8) == 0,
          "前段末个采样值的字节 != 后段标识");
    CHECK(memcmp(t + bhdr, SEGMENT_ID, 8) == 0, "B header id missing");

    /* count SEGMENT_ID occurrences: A header, A last sample, B header = 3 */
    int hits = 0;
    for (size_t i = 0; i + 8 <= len; i++)
        if (memcmp(t + i, SEGMENT_ID, 8) == 0) hits++;
    CHECK(hits == 3, "expected 3 id occurrences, got %d", hits);
}

static void test_calibration(void)
{
    size_t len;
    const uint8_t *t = tape_bytes(&len);
    Collector c;
    CHECK(parse_chunks(t, len, NULL, 0, &c) == 0, "whole-tape parse failed");
    check_readings(&c, "整带");
    if (c.n == 2) {
        CHECK(c.segs[0].seen == TAPE_A_COUNT, "A count != %d", TAPE_A_COUNT);
        CHECK(c.segs[1].seen == TAPE_B_COUNT, "B count != %d", TAPE_B_COUNT);
        CHECK(c.segs[0].end_ns ==
              TAPE_A_START_NS + (TAPE_A_COUNT - 1) * (int64_t)TAPE_PERIOD_NS,
              "A end time mismatch");
        CHECK(c.segs[1].end_ns ==
              TAPE_A_START_NS + (TAPE_A_COUNT + TAPE_B_COUNT - 1) * (int64_t)TAPE_PERIOD_NS,
              "B end time mismatch");
        CHECK(c.segs[0].hdr.channel == TAPE_CHANNEL &&
              c.segs[1].hdr.channel == TAPE_CHANNEL, "channel mismatch");
    }
}

static void test_splits_and_bytewise(void)
{
    size_t len;
    const uint8_t *t = tape_bytes(&len);
    Collector c;

    /* every possible single breakpoint: cut, then rejoin as two feeds */
    for (size_t i = 0; i <= len; i++) {
        char what[64];
        snprintf(what, sizeof what, "断点重续@%zu", i);
        CHECK(parse_chunks(t, i, t + i, len - i, &c) == 0,
              "split at %zu: parse error", i);
        if (failures) return;
        check_readings(&c, what);
        if (failures) return;
    }

    /* byte-by-byte */
    Parser p;
    Collector bc = { .n = 0 };
    parser_init(&p);
    p.on_segment_end = on_end;
    p.ctx = &bc;
    for (size_t i = 0; i < len; i++)
        CHECK(parser_feed(&p, t + i, 1) == 0, "bytewise parse error at %zu", i);
    check_readings(&bc, "逐字节");
}

static void test_desync(void)
{
    uint8_t junk[HEADER_LEN] = { 0 };
    Parser p;
    parser_init(&p);
    CHECK(parser_feed(&p, junk, sizeof junk) == -1, "desync not detected");
}

static void test_app_model(void)
{
    size_t len;
    const uint8_t *t = tape_bytes(&len);
    Collector c;
    parse_chunks(t, len, NULL, 0, &c);

    App a;
    app_init(&a);
    app_push_segment(&a, &c.segs[0]);
    app_push_segment(&a, &c.segs[1]);
    CHECK(app_total(&a) == TAPE_A_COUNT + TAPE_B_COUNT, "app total wrong");

    /* drag to the junction: global index of B's first sample */
    uint64_t b0 = TAPE_A_COUNT;
    int l = -1, r = -1;
    CHECK(app_boundary_at(&a, b0, &l, &r) && l == 0 && r == 1,
          "junction not detected at first sample of B");
    l = r = -1;
    CHECK(app_boundary_at(&a, b0 - 1, &l, &r) && l == 0 && r == 1,
          "junction not detected at last sample of A");
    CHECK(!app_boundary_at(&a, b0 - 2, &l, &r), "false junction");
    CHECK(!app_boundary_at(&a, b0 + 1, &l, &r), "false junction");

    /* readouts at the junction carry both segments' readings */
    char b1[128], b2[128], needle[32];
    app_format_seg(&a, 0, b1, sizeof b1);
    app_format_seg(&a, 1, b2, sizeof b2);
    snprintf(needle, sizeof needle, "点数=%d", TAPE_A_COUNT);
    CHECK(strstr(b1, needle), "A readout missing count: %s", b1);
    snprintf(needle, sizeof needle, "点数=%d", TAPE_B_COUNT);
    CHECK(strstr(b2, needle), "B readout missing count: %s", b2);
    CHECK(strstr(b1, "结束=") && strstr(b2, "结束="), "readout missing end time");

    /* boundary navigation */
    uint64_t nb;
    CHECK(app_next_boundary(&a, 0, +1, &nb) && nb == b0, "next boundary wrong");
    CHECK(app_next_boundary(&a, b0, +1, &nb) == 0, "unexpected 2nd boundary");
    CHECK(app_next_boundary(&a, app_total(&a) - 1, -1, &nb) && nb == b0,
          "prev boundary wrong");

    /* segment-wise playback: auto-pauses at the junction */
    a.play_rate = 100000.0;
    a.playing = 1;
    a.playhead = 0;
    app_play_tick(&a, 0.5);
    CHECK(!a.playing && a.playhead == b0,
          "playback did not pause at junction (playhead=%llu)",
          (unsigned long long)a.playhead);
    a.playing = 1;
    app_play_tick(&a, 5.0);
    CHECK(!a.playing && a.playhead == app_total(&a) - 1,
          "playback did not stop at tape end");

    /* viewport mapping */
    app_set_cols(&a, 100);
    a.spc = 8;
    a.view_start = 0;
    a.cursor = 400;
    app_cursor_visible(&a);
    CHECK(a.cursor >= a.view_start &&
          a.cursor < a.view_start + a.spc * (uint64_t)a.cols,
          "cursor not kept visible");
    app_free(&a);
}

/* ---- over-limit alarm engine ----
 *
 * One numbered measurement record is assembled (global ordinals 0..N-1,
 * monotonically timestamped) and replayed under seven burst regimes.
 * It contains four genuine over-limit episodes, one near-miss reset by
 * a brief dip, a three-point event whose points land in three different
 * transmissions, and a retransmitted final segment that must not ring a
 * second bell.
 */

#define AL_CH        1
#define AL_OTHER_CH  2
#define AL_LIMIT     10.0
#define AL_PERIOD_NS 100000ULL   /* 10 kHz logical clock */
#define AL_BASE_NS   1735689600000000000LL

typedef struct { uint16_t ch; double v; } Rec;

static const Rec g_recs[] = {
    /* event 1: plain three-point run, one transmission (strict > limit) */
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 13.0 }, { AL_CH, 5.0 },
    /* near miss: two over, then a brief dip breaks the count; the next
     * single over sample cannot complete a fresh three-point run */
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 9.0 }, { AL_CH, 11.0 },
    { AL_CH, 5.0 }, { AL_CH, 5.0 },
    /* event 2: three over-limit points spread over three transmissions */
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 13.0 }, { AL_CH, 5.0 },
    /* interleaved other-channel burst: must be completely ignored */
    { AL_OTHER_CH, 99.0 }, { AL_OTHER_CH, 99.0 }, { AL_OTHER_CH, 99.0 },
    /* event 3: a dip inside an over-limit spell resets the streak; the
     * next three over-limit samples form one (and only one) event */
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 8.0 },
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 13.0 }, { AL_CH, 5.0 },
    /* event 4: a long run rings exactly once; its tail is later
     * retransmitted and must not ring again */
    { AL_CH, 11.0 }, { AL_CH, 12.0 }, { AL_CH, 13.0 },
    { AL_CH, 14.0 }, { AL_CH, 15.0 }, { AL_CH, 5.0 },
};
#define NREC (sizeof(g_recs) / sizeof(g_recs[0]))

/* stream cut points (global indices where a new transmission begins).
 * Event 2's three over-limit points (globals 10,11,12) sit one each in
 * transmissions 1,2,3 so its receipt must count three transmissions. */
static const uint64_t g_cuts[] = { 0, 10, 11, 12, 16, 22, 26, NREC };
#define NCUT (sizeof(g_cuts) / sizeof(g_cuts[0]) - 1)
/* index of the segment re-sent at the end (contains event 4's tail) */
#define RETRANS_SEG 6

static int64_t rec_ts(uint64_t idx)
{
    return AL_BASE_NS + (int64_t)(idx * AL_PERIOD_NS);
}

typedef struct {
    AlarmEvent ev[32];
    int n;
    int bells;       /* live rings */
    int auditions;   /* NULL-event callbacks */
} AlarmCollector;

static void collect_alarm(void *ctx, const AlarmEvent *ev)
{
    AlarmCollector *c = ctx;
    if (!ev) { c->auditions++; return; }
    if (c->n < (int)(sizeof(c->ev) / sizeof(c->ev[0])))
        c->ev[c->n++] = *ev;
    if (ev->live) c->bells++;
}

/* transmission (segment index) owning global ordinal g */
static uint64_t rec_seg_of(uint64_t g)
{
    for (size_t k = 0; k < NCUT; k++)
        if (g >= g_cuts[k] && g < g_cuts[k + 1])
            return k;
    return NCUT - 1;
}

/* A transmission's identity is its record start timestamp (the time of
 * its first sample). */
static int64_t rec_seg_start(uint64_t seg)
{
    return rec_ts(g_cuts[seg]);
}

/* Drive one engine over the record in bursts of `chunk` samples, sleeping
 * gap_us microseconds between bursts. A burst may straddle several
 * transmissions; each sample keeps its transmission's start-timestamp
 * identity, so burst size changes delivery packaging only. The final
 * segment is retransmitted once replaying that same identity. */
static void drive_record(AlarmEngine *e, unsigned chunk, unsigned gap_us)
{
    struct timespec gap = { 0, (long)gap_us * 1000 };
    uint64_t sent = 0;
    while (sent < NREC) {
        uint64_t take = NREC - sent;
        if (take > chunk) take = chunk;
        for (uint64_t i = 0; i < take; i++, sent++) {
            uint64_t seg = rec_seg_of(sent);
            alarm_feed(e, g_recs[sent].ch, g_recs[sent].v,
                       rec_ts(sent), sent, rec_seg_start(seg),
                       sent - g_cuts[seg]);
        }
        if (gap_us && sent < NREC) nanosleep(&gap, NULL);
    }
    /* retransmit the last segment verbatim, replaying its original
     * transmission identity: same start timestamp, same local ordinals */
    uint64_t rs = g_cuts[RETRANS_SEG], re = g_cuts[RETRANS_SEG + 1];
    for (uint64_t i = rs; i < re; i++)
        alarm_feed(e, g_recs[i].ch, g_recs[i].v, rec_ts(i), i,
                   rec_seg_start(RETRANS_SEG), i - rs);
}

static void check_events(const AlarmCollector *c, int live, const char *what)
{
    CHECK(c->n == 4, "%s: 应有4个真越限事件, 实得 %d", what, c->n);
    if (c->n != 4) return;
    /* third-sample ordinals: 2, 12, 22, 26 */
    static const uint64_t third[4] = { 2, 12, 22, 26 };
    for (int i = 0; i < 4; i++) {
        const AlarmEvent *ev = &c->ev[i];
        CHECK(ev->id == (unsigned)(i + 1), "%s: 回执编号 %u != %d",
              what, ev->id, i + 1);
        CHECK(ev->third_global == third[i],
              "%s: 事件%d 回执未定位到第三个样点 (得 %llu 想 %llu)",
              what, i + 1, (unsigned long long)ev->third_global,
              (unsigned long long)third[i]);
        CHECK(ev->channel == AL_CH && ev->limit == AL_LIMIT,
              "%s: 事件%d 通道/限值错误", what, i + 1);
        CHECK(ev->third_ns == rec_ts(third[i]),
              "%s: 事件%d 时间戳错误", what, i + 1);
        CHECK(ev->live == live, "%s: 事件%d 现场/排练标志错误", what, i + 1);
    }
    CHECK(c->ev[1].transmissions == 3,
          "%s: 跨传输事件应计3个传输, 得 %d", what, c->ev[1].transmissions);
    CHECK(c->ev[0].transmissions == 1,
          "%s: 单传输事件应计1个传输, 得 %d", what, c->ev[0].transmissions);
    CHECK(c->ev[2].transmissions == 2 && c->ev[3].transmissions == 2,
          "%s: 跨段事件3/4应各计2个传输, 得 %d/%d",
          what, c->ev[2].transmissions, c->ev[3].transmissions);
    int want_bells = live ? 4 : 0;
    CHECK(c->bells == want_bells,
          "%s: 响铃次数 %d != %d (排练须静音)", what, c->bells, want_bells);
}

/* seven burst regimes: chunk size x inter-burst gap */
static const struct { unsigned chunk; unsigned gap_us; } g_bursts[7] = {
    { 1, 0 }, { 2, 0 }, { 3, 0 }, { 5, 100 }, { 8, 500 },
    { 13, 2000 }, { 29, 5000 },
};

static void test_alarm_bursts(void)
{
    for (int b = 0; b < 7; b++) {
        char what[48];
        snprintf(what, sizeof what, "突发间隔#%d (块=%u 间隔=%uus)",
                 b + 1, g_bursts[b].chunk, g_bursts[b].gap_us);
        AlarmEngine e;
        AlarmCollector c = { .n = 0, .bells = 0, .auditions = 0 };
        alarm_init(&e);
        e.on_event = collect_alarm;
        e.ctx = &c;
        alarm_config(&e, AL_CH, AL_LIMIT, 1);
        drive_record(&e, g_bursts[b].chunk, g_bursts[b].gap_us);
        check_events(&c, 1, what);

        /* same tape as silent rehearsal: four receipts, zero bells */
        AlarmEngine r;
        AlarmCollector rc = { .n = 0, .bells = 0, .auditions = 0 };
        alarm_init(&r);
        r.on_event = collect_alarm;
        r.ctx = &rc;
        alarm_config(&r, AL_CH, AL_LIMIT, 0);
        drive_record(&r, g_bursts[b].chunk, g_bursts[b].gap_us);
        check_events(&rc, 0, what);
    }
}

static void test_alarm_misc(void)
{
    /* wrong channel: nothing ever fires */
    AlarmEngine e;
    AlarmCollector c = { 0 };
    alarm_init(&e);
    e.on_event = collect_alarm;
    e.ctx = &c;
    alarm_config(&e, 7, AL_LIMIT, 1);
    drive_record(&e, 4, 0);
    CHECK(c.n == 0 && c.bells == 0, "错误通道不应报警");

    /* audition rings once and leaves no receipt */
    AlarmEngine a;
    AlarmCollector ac = { 0 };
    alarm_init(&a);
    a.on_event = collect_alarm;
    a.ctx = &ac;
    alarm_config(&a, AL_CH, AL_LIMIT, 1);
    alarm_audition(&a);
    CHECK(ac.auditions == 1 && ac.n == 0 && ac.bells == 0,
          "试听应只响一次且无回执");

    /* disarmed engine ignores the same record entirely */
    AlarmEngine d;
    AlarmCollector dc = { 0 };
    alarm_init(&d);
    d.on_event = collect_alarm;
    d.ctx = &dc;
    drive_record(&d, 4, 0);
    CHECK(dc.n == 0, "未布防不应产生事件");
}

/* Latency at 6000 observations/s: from the moment the third over-limit
 * sample enters the engine until the bell callback returns must stay
 * under 100 ms. Samples arrive in 600-point bursts at 100 ms cadence;
 * each burst starts a fresh three-point run. */
/* bell callback used by the latency test: the measured interval ends
 * inside this call, so the full engine->bell path is included */
static void latency_bell(void *ctx, const AlarmEvent *ev)
{
    int *rings = ctx;
    if (ev && ev->live) (*rings)++;
}

static void test_alarm_latency(void)
{
    enum { BURSTS = 12, BURST = 600 };
    AlarmEngine e;
    int rings = 0;
    alarm_init(&e);
    e.on_event = latency_bell;
    e.ctx = &rings;
    alarm_config(&e, AL_CH, AL_LIMIT, 1);

    struct timespec gap = { 0, 100 * 1000 * 1000 };
    double worst_ms = 0.0;
    uint64_t g = 0;
    for (int k = 0; k < BURSTS; k++) {
        struct timespec t0, t1;
        int64_t seg_start = rec_ts(g);   /* each burst is a transmission */
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < BURST; i++) {
            double v = (i < 3) ? 11.0 : 5.0;
            alarm_feed(&e, AL_CH, v, rec_ts(g), g, seg_start, (uint64_t)i);
            g++;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 +
                    (t1.tv_nsec - t0.tv_nsec) / 1.0e6;
        if (ms > worst_ms) worst_ms = ms;
        if (k + 1 < BURSTS) nanosleep(&gap, NULL);
    }
    CHECK(e.events == BURSTS, "延迟实测: 应产生 %d 次事件, 得 %zu",
          BURSTS, e.events);
    CHECK(rings == BURSTS, "延迟实测: 应响铃 %d 次, 得 %d", BURSTS, rings);
    CHECK(worst_ms < 100.0,
          "6000点/秒: 第三点到铃声 %.3fms 超过 100ms 上限", worst_ms);
    printf("  延迟实测: %d 个突发 @6000点/秒, 最差 %.3fms (<100ms)\n",
           BURSTS, worst_ms);
}

int cmd_selftest(void)
{
    test_header_roundtrip();
    test_collision_property();
    test_calibration();
    test_splits_and_bytewise();
    test_desync();
    test_app_model();
    test_alarm_bursts();
    test_alarm_misc();
    test_alarm_latency();
    if (failures) {
        printf("selftest: %d failure(s)\n", failures);
        return 1;
    }
    printf("selftest: PASS (断点重续 %zu 处 + 逐字节, 读数全部吻合标定原带; "
           "报警: 七种突发间隔各4事件/重传不重复响铃, 排练静音)\n",
           (size_t)(2 * HEADER_LEN + (TAPE_A_COUNT + TAPE_B_COUNT) * 8) + 1);
    return 0;
}

/* ---- verify: print both segments' readings vs calibration ---- */

int cmd_verify(void)
{
    size_t len;
    const uint8_t *t = tape_bytes(&len);
    Collector c;
    if (parse_chunks(t, len, NULL, 0, &c) != 0 || c.n != 2) {
        printf("FAIL: 试带解析失败\n");
        return 1;
    }
    int bad = 0;
    App a;
    app_init(&a);
    app_push_segment(&a, &c.segs[0]);
    app_push_segment(&a, &c.segs[1]);
    for (int i = 0; i < 2; i++) {
        SegStats exp;
        tape_expected(i, &exp);
        char got[128], want[128];
        app_format_seg(&a, i, got, sizeof got);
        int ok = seg_equal(&c.segs[i], &exp);
        if (!ok) bad = 1;
        char tbuf[40];
        fmt_ns(exp.end_ns, tbuf);
        snprintf(want, sizeof want,
                 "段%d 通道=%u 点数=%llu 最小=%.6g 最大=%.6g 结束=%s",
                 i, (unsigned)exp.hdr.channel, (unsigned long long)exp.seen,
                 exp.min, exp.max, tbuf);
        printf("%s 读数: %s\n", ok ? "OK " : "BAD", got);
        printf("%s 标定: %s\n", ok ? "OK " : "BAD", want);
    }
    app_free(&a);
    printf("%s: 两个分段的读数%s吻合标定原带\n", bad ? "FAIL" : "PASS",
           bad ? "不" : "");
    return bad;
}
