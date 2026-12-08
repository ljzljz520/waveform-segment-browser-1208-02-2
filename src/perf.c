/* perf: sustained-ingest benchmark (two threads = two cores).
 *
 * Generator thread paces itself to --rate points/s for --duration
 * seconds, serializes segments, and pushes bytes through a bounded
 * blocking ring (backpressure, never drops).  Consumer thread parses.
 * A sampler thread tracks peak VmRSS.  Exit status is non-zero if any
 * point is lost or the RSS delta over the idle baseline reaches 96 MiB.
 *
 * source: same generator writing the byte stream to stdout.
 * ingest: parse a stream from stdin and report totals.
 */
#include "app.h"
#include "gen.h"
#include "parser.h"
#include "util.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RING_CAP (1u << 20) /* 1 MiB bounded ring */

typedef struct {
    uint8_t buf[RING_CAP];
    size_t head, tail, len;
    int done;
    pthread_mutex_t mu;
    pthread_cond_t not_full, not_empty;
} Ring;

static void ring_init(Ring *r)
{
    memset(r, 0, sizeof(*r));
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->not_full, NULL);
    pthread_cond_init(&r->not_empty, NULL);
}

static void ring_push(Ring *r, const uint8_t *data, size_t n)
{
    size_t off = 0;
    while (off < n) {
        pthread_mutex_lock(&r->mu);
        while (r->len == RING_CAP)
            pthread_cond_wait(&r->not_full, &r->mu);
        size_t space = RING_CAP - r->len;
        size_t chunk = n - off < space ? n - off : space;
        for (size_t i = 0; i < chunk; i++) {
            r->buf[r->head] = data[off + i];
            r->head = (r->head + 1) % RING_CAP;
        }
        r->len += chunk;
        pthread_cond_signal(&r->not_empty);
        pthread_mutex_unlock(&r->mu);
        off += chunk;
    }
}

static size_t ring_pop(Ring *r, uint8_t *out, size_t max)
{
    pthread_mutex_lock(&r->mu);
    while (r->len == 0 && !r->done)
        pthread_cond_wait(&r->not_empty, &r->mu);
    size_t n = r->len < max ? r->len : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = r->buf[r->tail];
        r->tail = (r->tail + 1) % RING_CAP;
    }
    r->len -= n;
    pthread_cond_signal(&r->not_full);
    pthread_mutex_unlock(&r->mu);
    return n;
}

static void ring_close(Ring *r)
{
    pthread_mutex_lock(&r->mu);
    r->done = 1;
    pthread_cond_signal(&r->not_empty);
    pthread_mutex_unlock(&r->mu);
}

/* ---------------- generator ---------------- */

typedef struct {
    uint64_t rate;      /* points per second */
    uint64_t duration;  /* seconds */
    Ring *ring;         /* if NULL, write to stdout */
    uint64_t points;    /* points emitted */
} GenArgs;

static void sleep_until(const struct timespec *t)
{
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, t, NULL);
}

static void gen_run(GenArgs *g)
{
    uint64_t count = g->rate;          /* one segment per second */
    uint64_t period = 1000000000ULL / g->rate;
    size_t seglen = HEADER_LEN + (size_t)count * 8;
    uint8_t *seg = malloc(seglen);
    int64_t start = 1735689600000000000LL;

    struct timespec t0, deadline;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    for (uint64_t s = 0; s < g->duration; s++) {
        size_t n = gen_segment(seg, s, 1, count, start, period);
        start += (int64_t)(count * period);
        if (g->ring) {
            ring_push(g->ring, seg, n);
        } else {
            size_t off = 0;
            while (off < n) {
                ssize_t w = write(STDOUT_FILENO, seg + off, n - off);
                if (w <= 0) { perror("write"); exit(2); }
                off += (size_t)w;
            }
        }
        g->points += count;
        deadline = t0;
        deadline.tv_sec += (time_t)(s + 1);
        sleep_until(&deadline);
    }
    free(seg);
}

static void *gen_thread(void *arg)
{
    gen_run(arg);
    return NULL;
}

/* ---------------- consumer ---------------- */

typedef struct {
    Ring *ring;
    Parser parser;
    App app;            /* retains per-segment aggregates like the browser */
} ConsArgs;

static void cons_on_end(void *ctx, const SegStats *seg)
{
    app_push_segment(ctx, seg);
}

static void *cons_thread(void *arg)
{
    ConsArgs *c = arg;
    parser_init(&c->parser);
    c->parser.on_segment_end = cons_on_end;
    c->parser.ctx = &c->app;
    uint8_t buf[65536];
    size_t n;
    while ((n = ring_pop(c->ring, buf, sizeof buf)) > 0)
        if (parser_feed(&c->parser, buf, n) != 0) {
            fprintf(stderr, "stream desync\n");
            exit(3);
        }
    return NULL;
}

/* ---------------- RSS sampler ---------------- */

typedef struct {
    volatile int stop;
    long peak;
} SamplerArgs;

static void *sampler_thread(void *arg)
{
    SamplerArgs *s = arg;
    while (!s->stop) {
        long r = rss_self_kib();
        if (r > s->peak) s->peak = r;
        struct timespec ts = { 0, 100000000 };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

/* ---------------- subcommands ---------------- */

int cmd_perf(uint64_t rate, uint64_t duration)
{
    Ring ring;
    ring_init(&ring);

    GenArgs g = { .rate = rate, .duration = duration, .ring = &ring, .points = 0 };
    ConsArgs c = { .ring = &ring };
    app_init(&c.app);
    SamplerArgs s = { .stop = 0, .peak = 0 };

    pthread_t gt, ct, st;
    pthread_create(&ct, NULL, cons_thread, &c);
    pthread_create(&st, NULL, sampler_thread, &s);

    struct timespec warm = { 0, 300000000 };
    nanosleep(&warm, NULL);
    long baseline = rss_self_kib();

    pthread_create(&gt, NULL, gen_thread, &g);
    pthread_join(gt, NULL);
    ring_close(&ring);
    pthread_join(ct, NULL);
    s.stop = 1;
    pthread_join(st, NULL);

    uint64_t want = rate * duration;
    uint64_t got = c.parser.total_samples;
    long delta = s.peak - baseline;
    int ok = (got == want) && (delta >= 0) && (delta < 96 * 1024);

    printf("perf: rate=%llu duration=%llus\n",
           (unsigned long long)rate, (unsigned long long)duration);
    printf("points_generated=%llu\n", (unsigned long long)g.points);
    printf("points_parsed=%llu\n", (unsigned long long)got);
    printf("segments=%llu\n", (unsigned long long)c.parser.total_segments);
    printf("segments_retained=%d\n", app_nseg(&c.app));
    printf("rss_baseline_kib=%ld\n", baseline);
    printf("rss_peak_kib=%ld\n", s.peak);
    printf("rss_delta_kib=%ld\n", delta);
    printf("%s: %s, RSS增量 %.1f MiB (< 96 MiB)\n",
           ok ? "PASS" : "FAIL",
           got == want ? "无丢点" : "丢点!",
           delta / 1024.0);
    app_free(&c.app);
    return ok ? 0 : 1;
}

int cmd_source(uint64_t rate, uint64_t duration)
{
    GenArgs g = { .rate = rate, .duration = duration, .ring = NULL, .points = 0 };
    gen_run(&g);
    return 0;
}

int cmd_ingest(uint64_t expect)
{
    Parser p;
    App app;
    parser_init(&p);
    app_init(&app);
    p.on_segment_end = cons_on_end;
    p.ctx = &app;
    uint8_t buf[65536];
    ssize_t n;
    while ((n = read(STDIN_FILENO, buf, sizeof buf)) > 0)
        if (parser_feed(&p, buf, (size_t)n) != 0) {
            fprintf(stderr, "stream desync\n");
            return 3;
        }
    long rss = rss_self_kib();
    printf("points_parsed=%llu\n", (unsigned long long)p.total_samples);
    printf("segments=%llu\n", (unsigned long long)p.total_segments);
    printf("segments_retained=%d\n", app_nseg(&app));
    printf("rss_kib=%ld\n", rss);
    app_free(&app);
    if (expect && p.total_samples != expect) {
        printf("FAIL: expect %llu points\n", (unsigned long long)expect);
        return 1;
    }
    printf("PASS\n");
    return 0;
}
