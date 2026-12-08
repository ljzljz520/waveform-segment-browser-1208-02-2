/* Browser model: segment index, cursor, viewport, playback.
 *
 * Terminal-independent; the TUI drives this and renders its state.
 * Global sample index g addresses the concatenation of all segments;
 * segment i occupies [gstart[i], gstart[i] + count_i).
 */
#ifndef WB_APP_H
#define WB_APP_H

#include "stats.h"

typedef struct {
    SegStats *segs;
    uint64_t *gstart;   /* global index of each segment's first sample */
    size_t    nseg, cap;
    uint64_t  total;    /* samples in completed segments */

    /* in-progress segment (owned by the parser, mirrored here) */
    const SegStats *live;
    uint64_t live_gstart;

    /* view */
    uint64_t view_start;    /* global index at left edge */
    uint64_t spc;           /* samples per column (zoom) */
    int      cols;          /* viewport width in columns */
    uint64_t cursor;        /* global sample index under the cursor */

    /* playback: advances playhead, auto-pauses at each segment
     * boundary so playback proceeds segment by segment */
    int      playing;
    uint64_t playhead;
    double   play_rate;     /* samples per second */
} App;

void app_init(App *a);
void app_free(App *a);

/* Append a completed segment (deep-copied). */
void app_push_segment(App *a, const SegStats *s);
void app_set_live(App *a, const SegStats *live);

uint64_t app_total(const App *a);              /* incl. live segment */
int      app_nseg(const App *a);               /* incl. live segment */

/* Segment containing global index g, or -1. */
int  app_seg_at(const App *a, uint64_t g);
/* Global start index of segment idx (must exist). */
uint64_t app_seg_gstart(const App *a, int idx);
const SegStats *app_seg(const App *a, int idx);

/* If g sits on a segment junction (last sample of left segment or first
 * sample of right segment), return 1 and set left/right out-params. */
int  app_boundary_at(const App *a, uint64_t g, int *left, int *right);
/* Global index of the next junction strictly after / before g
 * (junction position = first sample of the right segment). */
int  app_next_boundary(const App *a, uint64_t g, int dir, uint64_t *out);

void app_set_cols(App *a, int cols);
void app_clamp_view(App *a);
void app_move_cursor(App *a, int64_t delta);
void app_snap_cursor(App *a);       /* snap to junction if within spc/2 */
void app_cursor_visible(App *a);

/* Advance playback by elapsed seconds; stops (paused) on a junction. */
void app_play_tick(App *a, double dt_s);

/* min/max over the global sample range visible in column x. */
void app_col_range(const App *a, int x, double *lo, double *hi);

/* One-line segment reading: "段2 通道=3 点数=233 最小=… 最大=… 结束=…". */
void app_format_seg(const App *a, int idx, char *buf, size_t n);

#endif
