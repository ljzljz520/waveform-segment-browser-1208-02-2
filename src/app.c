#include "app.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void app_init(App *a)
{
    memset(a, 0, sizeof(*a));
    a->spc = 1;
    a->cols = 80;
    a->play_rate = 100.0;
}

void app_free(App *a)
{
    free(a->segs);
    free(a->gstart);
}

void app_push_segment(App *a, const SegStats *s)
{
    if (a->nseg == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 16;
        a->segs = realloc(a->segs, a->cap * sizeof(*a->segs));
        a->gstart = realloc(a->gstart, a->cap * sizeof(*a->gstart));
    }
    a->gstart[a->nseg] = a->total;
    a->segs[a->nseg] = *s;
    a->nseg++;
    a->total += s->seen;
}

void app_set_live(App *a, const SegStats *live)
{
    a->live = live;
    a->live_gstart = a->total;
}

uint64_t app_total(const App *a)
{
    return a->total + (a->live ? a->live->seen : 0);
}

int app_nseg(const App *a)
{
    return (int)a->nseg + (a->live ? 1 : 0);
}

uint64_t app_seg_gstart(const App *a, int idx)
{
    if (idx < (int)a->nseg) return a->gstart[idx];
    return a->live_gstart;
}

const SegStats *app_seg(const App *a, int idx)
{
    if (idx < (int)a->nseg) return &a->segs[idx];
    return a->live;
}

int app_seg_at(const App *a, uint64_t g)
{
    int n = app_nseg(a);
    if (n == 0 || g >= app_total(a)) return -1;
    int lo = 0, hi = n - 1, ans = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (app_seg_gstart(a, mid) <= g) { ans = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

int app_boundary_at(const App *a, uint64_t g, int *left, int *right)
{
    int n = app_nseg(a);
    for (int i = 1; i < n; i++) {
        uint64_t b = app_seg_gstart(a, i);
        if (g == b || g + 1 == b) {
            *left = i - 1;
            *right = i;
            return 1;
        }
    }
    return 0;
}

int app_next_boundary(const App *a, uint64_t g, int dir, uint64_t *out)
{
    int n = app_nseg(a);
    if (dir > 0) {
        for (int i = 1; i < n; i++) {
            uint64_t b = app_seg_gstart(a, i);
            if (b > g) { *out = b; return 1; }
        }
    } else {
        for (int i = n - 1; i >= 1; i--) {
            uint64_t b = app_seg_gstart(a, i);
            if (b < g) { *out = b; return 1; }
        }
    }
    return 0;
}

void app_set_cols(App *a, int cols)
{
    if (cols < 4) cols = 4;
    a->cols = cols;
    app_clamp_view(a);
}

void app_clamp_view(App *a)
{
    uint64_t total = app_total(a);
    if (a->spc < 1) a->spc = 1;
    uint64_t span = a->spc * (uint64_t)a->cols;
    if (span >= total) {
        a->view_start = 0;
    } else if (a->view_start + span > total) {
        a->view_start = total - span;
    }
    if (a->cursor >= total && total > 0) a->cursor = total - 1;
}

void app_move_cursor(App *a, int64_t delta)
{
    int64_t g = (int64_t)a->cursor + delta;
    uint64_t total = app_total(a);
    if (g < 0) g = 0;
    if (!total) g = 0;
    else if ((uint64_t)g >= total) g = (int64_t)total - 1;
    a->cursor = (uint64_t)g;
    app_cursor_visible(a);
}

void app_snap_cursor(App *a)
{
    int l, r;
    uint64_t g = a->cursor;
    if (!app_boundary_at(a, g, &l, &r)) {
        /* snap to nearest junction within half a column */
        uint64_t b;
        if (app_next_boundary(a, g, +1, &b) && b - g <= a->spc / 2 + 1)
            a->cursor = b;
        else if (app_next_boundary(a, g, -1, &b) && g - b <= a->spc / 2 + 1)
            a->cursor = b;
    }
}

void app_cursor_visible(App *a)
{
    uint64_t span = a->spc * (uint64_t)a->cols;
    if (a->cursor < a->view_start)
        a->view_start = a->cursor;
    else if (a->cursor >= a->view_start + span)
        a->view_start = a->cursor - span + a->spc;
    app_clamp_view(a);
}

void app_play_tick(App *a, double dt_s)
{
    if (!a->playing) return;
    uint64_t total = app_total(a);
    if (total == 0) { a->playing = 0; return; }
    double adv = a->play_rate * dt_s;
    uint64_t target = a->playhead + (uint64_t)(adv < 1.0 ? 1.0 : adv);
    uint64_t b;
    if (app_next_boundary(a, a->playhead, +1, &b) && target >= b) {
        a->playhead = b;            /* junction reached: pause there */
        a->playing = 0;
        a->cursor = b;
    } else {
        if (target >= total) target = total - 1;
        a->playhead = target;
        a->cursor = target;
        if (target >= total - 1) a->playing = 0;
    }
    app_cursor_visible(a);
}

void app_col_range(const App *a, int x, double *lo, double *hi)
{
    uint64_t i0 = a->view_start + (uint64_t)x * a->spc;
    uint64_t i1 = i0 + a->spc;
    double l = 1.0, h = -1.0;
    int first = 1;
    int n = app_nseg(a);
    for (int i = 0; i < n; i++) {
        uint64_t gs = app_seg_gstart(a, i);
        const SegStats *s = app_seg(a, i);
        uint64_t ge = gs + s->seen;
        if (ge <= i0 || gs >= i1) continue;
        uint64_t lo_i = i0 > gs ? i0 - gs : 0;
        uint64_t hi_i = i1 < ge ? i1 - gs : s->seen;
        double sl, sh;
        segstats_range(s, lo_i, hi_i, &sl, &sh);
        if (first || sl < l) l = sl;
        if (first || sh > h) h = sh;
        first = 0;
    }
    *lo = l;
    *hi = h;
}

void app_format_seg(const App *a, int idx, char *buf, size_t n)
{
    const SegStats *s = app_seg(a, idx);
    char tbuf[40];
    fmt_ns(s->end_ns, tbuf);
    snprintf(buf, n, "段%d 通道=%u 点数=%llu 最小=%.6g 最大=%.6g 结束=%s",
             idx, (unsigned)s->hdr.channel,
             (unsigned long long)s->seen, s->min, s->max, tbuf);
}
