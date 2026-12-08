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
#include "app.h"
#include "parser.h"
#include "tape.h"
#include "util.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int cmd_selftest(void)
{
    test_header_roundtrip();
    test_collision_property();
    test_calibration();
    test_splits_and_bytewise();
    test_desync();
    test_app_model();
    if (failures) {
        printf("selftest: %d failure(s)\n", failures);
        return 1;
    }
    printf("selftest: PASS (断点重续 %zu 处 + 逐字节, 读数全部吻合标定原带)\n",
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
