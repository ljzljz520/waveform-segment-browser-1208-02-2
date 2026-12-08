/* Terminal UI: waveform canvas, draggable cursor, segment-wise playback.
 *
 * Input: keyboard + SGR mouse (press/drag/release, wheel).
 * The model (App) lives in app.c and is unit-tested headless; this file
 * only renders its state and forwards events.
 */
#include "alarm.h"
#include "app.h"
#include "parser.h"
#include "tape.h"
#include "util.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

typedef enum { PR_NONE, PR_CHANNEL, PR_LIMIT } PromptKind;

typedef struct {
    App app;
    Parser parser;
    AlarmEngine alarm;
    AlarmEvent  last_event;
    int      have_event;
    PromptKind prompt;
    char     input[40];
    int data_fd;          /* live stream fd, -1 for static tape */
    int key_fd;
    int running;
    int rows, cols;
    struct termios orig;
    int term_ok;
} Ui;

static volatile sig_atomic_t g_quit;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

/* ---------- parser -> app wiring ---------- */

static void on_begin(void *ctx, const SegStats *seg)
{
    Ui *ui = ctx;
    app_set_live(&ui->app, seg);
}

static void on_end(void *ctx, const SegStats *seg)
{
    Ui *ui = ctx;
    app_push_segment(&ui->app, seg);
    app_set_live(&ui->app, NULL);
}

static void on_sample(void *ctx, const SegStats *seg, double v,
                      uint64_t global_idx, uint64_t seg_seq)
{
    (void)seg_seq;
    Ui *ui = ctx;
    AlarmEngine *e = &ui->alarm;
    if (!e->armed) return;
    uint64_t local = seg->seen - 1;
    int64_t ts_ns = seg->hdr.start_ns +
                    (int64_t)(local * seg->hdr.period_ns);
    alarm_feed(e, seg->hdr.channel, v, ts_ns, global_idx,
               seg->hdr.start_ns, local);
}

static void on_alarm(void *ctx, const AlarmEvent *ev)
{
    Ui *ui = ctx;
    if (!ev) {
        fputc('\a', stdout);           /* audition: one ring, no receipt */
        fflush(stdout);
        return;
    }
    if (ev->live) {
        fputc('\a', stdout);
        fflush(stdout);
    }
    ui->last_event = *ev;
    ui->have_event = 1;
}

/* ---------- terminal ---------- */

static void term_restore(Ui *ui)
{
    if (!ui->term_ok) return;
    write(STDOUT_FILENO, "\x1b[?1002l\x1b[?1006l\x1b[?1003l", 24);
    write(STDOUT_FILENO, "\x1b[?1049l\x1b[?25h", 14);
    tcsetattr(ui->key_fd, TCSAFLUSH, &ui->orig);
    ui->term_ok = 0;
}

static int term_setup(Ui *ui)
{
    struct termios raw;
    if (tcgetattr(ui->key_fd, &ui->orig) != 0) return -1;
    raw = ui->orig;
    cfmakeraw(&raw);
    if (tcsetattr(ui->key_fd, TCSAFLUSH, &raw) != 0) return -1;
    write(STDOUT_FILENO, "\x1b[?1049h\x1b[?25l", 14);
    write(STDOUT_FILENO, "\x1b[?1000h\x1b[?1002h\x1b[?1006h", 24);
    ui->term_ok = 1;
    return 0;
}

static void term_size(Ui *ui)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        ui->cols = ws.ws_col;
        ui->rows = ws.ws_row;
    } else {
        ui->cols = 80;
        ui->rows = 24;
    }
    app_set_cols(&ui->app, ui->cols);
}

/* ---------- rendering ---------- */

#define WAVE_TOP 2
#define PANEL_H 6

typedef struct {
    char *buf;
    size_t len, cap;
} Out;

static void out(Out *o, const char *fmt, ...)
{
    va_list ap;
    while (1) {
        va_start(ap, fmt);
        int n = vsnprintf(o->buf + o->len, o->cap - o->len, fmt, ap);
        va_end(ap);
        if (n < 0) return;
        if (o->len + (size_t)n < o->cap) { o->len += (size_t)n; return; }
        o->cap *= 2;
        o->buf = realloc(o->buf, o->cap);
    }
}

static void out_at(Out *o, int row, int col)
{
    out(o, "\x1b[%d;%dH", row + 1, col + 1);
}

static void render(Ui *ui, Out *o)
{
    App *a = &ui->app;
    int cols = ui->cols;
    int wave_h = ui->rows - WAVE_TOP - PANEL_H;
    if (wave_h < 3) wave_h = 3;
    uint64_t total = app_total(a);
    int nseg = app_nseg(a);

    out(o, "\x1b[2J");

    /* title bar */
    int cur_seg = app_seg_at(a, a->cursor);
    out_at(o, 0, 0);
    const char *arm_txt;
    if (ui->alarm.armed)
        arm_txt = ui->alarm.live ? "现场布防" : "排练静默";
    else
        arm_txt = "未布防";
    out(o, "\x1b[7m 波形浏览器 wavebrowse \x1b[0m 段 %d/%d 位置 %llu/%llu "
           "%llu点/列 %s 报警[%s 通道=%u 限值=%g 事件=%zu]",
           cur_seg + 1, nseg,
           (unsigned long long)a->cursor, (unsigned long long)total,
           (unsigned long long)a->spc,
           a->playing ? "▶播放" : "■暂停",
           arm_txt, (unsigned)ui->alarm.channel, ui->alarm.limit,
           ui->alarm.events);

    /* junction marker row */
    {
        char *mark = calloc((size_t)cols, 1);
        for (int i = 1; i < nseg; i++) {
            uint64_t b = app_seg_gstart(a, i);
            if (b >= a->view_start && b < a->view_start + a->spc * (uint64_t)cols) {
                int x = (int)((b - a->view_start) / a->spc);
                if (x < cols) mark[x] = 1;
            }
        }
        out_at(o, 1, 0);
        for (int x = 0; x < cols; x++)
            out(o, mark[x] ? "\x1b[33m◆\x1b[0m" : " ");
        free(mark);
    }

    /* waveform columns */
    double gmin = 0, gmax = 0;
    {
        int first = 1;
        for (int x = 0; x < cols; x++) {
            double lo, hi;
            app_col_range(a, x, &lo, &hi);
            if (lo <= hi) {
                if (first || lo < gmin) gmin = lo;
                if (first || hi > gmax) gmax = hi;
                first = 0;
            }
        }
        if (first) { gmin = -1; gmax = 1; }
        if (gmax - gmin < 1e-12) { gmax += 0.5; gmin -= 0.5; }
    }
    int cursor_x = -1;
    if (a->cursor >= a->view_start &&
        a->cursor < a->view_start + a->spc * (uint64_t)cols)
        cursor_x = (int)((a->cursor - a->view_start) / a->spc);

    for (int x = 0; x < cols; x++) {
        double lo, hi;
        app_col_range(a, x, &lo, &hi);
        if (lo > hi) continue; /* no samples in this column */
        int seg = app_seg_at(a, a->view_start + (uint64_t)x * a->spc);
        const char *color = (seg % 2) ? "\x1b[32m" : "\x1b[36m";
        int y_hi = WAVE_TOP + (int)((gmax - hi) / (gmax - gmin) * (wave_h - 1));
        int y_lo = WAVE_TOP + (int)((gmax - lo) / (gmax - gmin) * (wave_h - 1));
        if (y_hi < WAVE_TOP) y_hi = WAVE_TOP;
        if (y_lo >= WAVE_TOP + wave_h) y_lo = WAVE_TOP + wave_h - 1;
        for (int y = y_hi; y <= y_lo; y++) {
            out_at(o, y, x);
            out(o, "%s█\x1b[0m", color);
        }
    }

    /* cursor line */
    if (cursor_x >= 0) {
        int l, r;
        int at_b = app_boundary_at(a, a->cursor, &l, &r);
        for (int y = WAVE_TOP; y < WAVE_TOP + wave_h; y++) {
            out_at(o, y, cursor_x);
            out(o, at_b ? "\x1b[1;33m┃\x1b[0m" : "\x1b[7m \x1b[0m");
        }
    }

    /* info panel */
    int pr = WAVE_TOP + wave_h;
    out_at(o, pr, 0);
    out(o, "\x1b[34m");
    for (int x = 0; x < cols; x++) out(o, "─");
    out(o, "\x1b[0m");
    int l, r;
    char buf[160];
    if (app_boundary_at(a, a->cursor, &l, &r)) {
        out_at(o, pr + 1, 0);
        out(o, "\x1b[1;33m◆ 两段交界处\x1b[0m");
        out_at(o, pr + 2, 0);
        app_format_seg(a, l, buf, sizeof buf);
        out(o, "◀ %s", buf);
        out_at(o, pr + 3, 0);
        app_format_seg(a, r, buf, sizeof buf);
        out(o, "▶ %s", buf);
    } else if (cur_seg >= 0) {
        out_at(o, pr + 1, 0);
        app_format_seg(a, cur_seg, buf, sizeof buf);
        out(o, "%s", buf);
        out_at(o, pr + 2, 0);
        const SegStats *s = app_seg(a, cur_seg);
        char t0[40];
        fmt_ns(s->hdr.start_ns, t0);
        out(o, "起始=%s 周期=%lluns",
            t0, (unsigned long long)s->hdr.period_ns);
    }
    out_at(o, pr + 4, 0);
    if (ui->have_event) {
        const AlarmEvent *ev = &ui->last_event;
        out(o, "%s 回执#%u 通道=%u 限值=%g 第三点=%llu 值=%.6g 跨传输=%d",
            ev->live ? "\x1b[1;31m现场报警" : "\x1b[1;35m排练回放",
            ev->id, (unsigned)ev->channel, ev->limit,
            (unsigned long long)ev->third_global, ev->third_value,
            ev->transmissions);
        out(o, "\x1b[0m");
    } else {
        out(o, "\x1b[2m暂无报警回执\x1b[0m");
    }
    out_at(o, pr + 5, 0);
    out(o, "\x1b[2m[空格]逐段 [n/p]跳段 [+/-]缩放 [0]全览 [c]通道 [l]限值 "
           "[a]布防 [b]试听 [r]排练 [q]退出\x1b[0m");

    if (ui->prompt != PR_NONE) {
        out_at(o, ui->rows - 1, 0);
        out(o, "\x1b[7m %s%s \x1b[0m",
            ui->prompt == PR_CHANNEL ? "报警通道(0-65535): " : "超限阈值: ",
            ui->input);
    }
    out_at(o, ui->rows - 1, ui->cols - 1);
}

/* ---------- input ---------- */

static void prompt_start(Ui *ui, PromptKind kind)
{
    ui->prompt = kind;
    ui->input[0] = '\0';
}

/* Enter on a prompt: update the watched channel/limit without changing
 * the armed/disarmed state (configuring a value is not arming). Returns
 * 1 if the prompt stays open on a bad value, 0 once accepted. */
static int prompt_commit(Ui *ui)
{
    char *end = NULL;
    errno = 0;
    int was_armed = ui->alarm.armed;
    int was_live = ui->alarm.live;
    if (ui->prompt == PR_CHANNEL) {
        unsigned long v = strtoul(ui->input, &end, 10);
        if (errno || !end || *end || v > 65535) { prompt_start(ui, PR_CHANNEL); return 1; }
        alarm_config(&ui->alarm, (uint16_t)v, ui->alarm.limit, was_live);
    } else {
        double v = strtod(ui->input, &end);
        if (errno || !end || *end) { prompt_start(ui, PR_LIMIT); return 1; }
        alarm_config(&ui->alarm, ui->alarm.channel, v, was_live);
    }
    if (!was_armed) alarm_disarm(&ui->alarm);
    ui->prompt = PR_NONE;
    return 0;
}

static void run_rehearsal(Ui *ui)
{
    /* Silent replay of the record in view: fresh engine, bell suppressed. */
    alarm_config(&ui->alarm, ui->alarm.channel, ui->alarm.limit, 0);
    if (ui->data_fd < 0) {
        size_t len;
        const uint8_t *t = tape_bytes(&len);
        Parser replay;
        parser_init(&replay);
        replay.on_sample = on_sample;
        replay.ctx = ui;
        parser_feed(&replay, t, len);
    }
    /* live streams are already seen samples; re-reading the fd is not
     * possible, so rehearsal covers the retained segments on stream end */
}

static void zoom(App *a, int dir)
{
    if (dir > 0)
        a->spc = a->spc >= 2 ? a->spc / 2 : 1;
    else
        a->spc = a->spc < (1ULL << 40) ? a->spc * 2 : a->spc;
    app_clamp_view(a);
}

static void fit_all(App *a)
{
    uint64_t total = app_total(a);
    a->spc = total / (uint64_t)a->cols + 1;
    if (a->spc < 1) a->spc = 1;
    a->view_start = 0;
    app_clamp_view(a);
}

static void mouse_event(Ui *ui, int b, int x, int y, int press)
{
    App *a = &ui->app;
    int wave_h = ui->rows - WAVE_TOP - PANEL_H;
    if (y < WAVE_TOP || y >= WAVE_TOP + wave_h) return;
    if (b & 64) { /* wheel: bit 6 set, bit 0 = direction */
        int64_t step = (int64_t)(a->spc * (uint64_t)ui->cols / 4);
        if (step < 1) step = 1;
        int64_t vs = (int64_t)a->view_start + ((b & 1) ? step : -step);
        a->view_start = vs < 0 ? 0 : (uint64_t)vs;
        app_clamp_view(a);
        return;
    }
    if (!press) return;                   /* release: ignore */
    /* left press or drag (bit 5 = motion): move cursor to this column */
    uint64_t g = a->view_start + (uint64_t)x * a->spc;
    uint64_t total = app_total(a);
    if (total && g >= total) g = total - 1;
    a->cursor = g;
    app_snap_cursor(a);
    app_cursor_visible(a);
}

/* Parse one escape/byte sequence; return bytes consumed. */
static int handle_input(Ui *ui, const char *buf, int n)
{
    App *a = &ui->app;
    unsigned char c = buf[0];

    if (ui->prompt != PR_NONE) {
        if (c == 0x1b) {
            if (n >= 3 && buf[1] == '[') {
                int len = 3;
                while (len < n && buf[len] >= '0' && buf[len] <= '9') len++;
                if (len < n && buf[len] == ';') {
                    len++;
                    while (len < n && buf[len] >= '0' && buf[len] <= '9') len++;
                }
                if (len < n) len++;
                return len;           /* arrows/keys: swallow */
            }
            ui->prompt = PR_NONE;     /* ESC cancels */
            return 1;
        }
        if (c == '\r' || c == '\n') { prompt_commit(ui); return 1; }
        if (c == 0x7f || c == 0x08) {
            size_t l = strlen(ui->input);
            if (l) ui->input[l - 1] = '\0';
            return 1;
        }
        size_t l = strlen(ui->input);
        int ok = (ui->prompt == PR_CHANNEL) ? isdigit(c)
                 : (isdigit(c) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E');
        if (ok && l + 1 < sizeof(ui->input)) ui->input[l] = (char)c, ui->input[l + 1] = '\0';
        return 1;
    }

    if (c == 0x1b && n >= 3 && buf[1] == '[' && buf[2] == '<') {
        /* SGR mouse: ESC [ < b ; x ; y (M|m) */
        int i = 3, b = 0, x = 0, y = 0;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') b = b * 10 + buf[i++] - '0';
        if (i >= n || buf[i] != ';') return n;
        i++;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') x = x * 10 + buf[i++] - '0';
        if (i >= n || buf[i] != ';') return n;
        i++;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') y = y * 10 + buf[i++] - '0';
        if (i >= n) return n;
        char fin = buf[i++];
        mouse_event(ui, b, x - 1, y - 1, fin == 'M');
        return i;
    }
    if (c == 0x1b && n >= 3 && buf[1] == '[') {
        if (buf[2] == 'C') { app_move_cursor(a, 1); return 3; }
        if (buf[2] == 'D') { app_move_cursor(a, -1); return 3; }
        if (n >= 6 && buf[2] == '1' && buf[3] == ';' && buf[4] == '2') {
            if (buf[5] == 'C') { app_move_cursor(a, (int64_t)a->spc); return 6; }
            if (buf[5] == 'D') { app_move_cursor(a, -(int64_t)a->spc); return 6; }
        }
        if (n >= 4 && buf[2] == '5' && buf[3] == '~') {
            app_move_cursor(a, -(int64_t)(a->spc * (uint64_t)a->cols / 2));
            return 4;
        }
        if (n >= 4 && buf[2] == '6' && buf[3] == '~') {
            app_move_cursor(a, (int64_t)(a->spc * (uint64_t)a->cols / 2));
            return 4;
        }
        if (n >= 3 && buf[2] == 'H') { a->cursor = 0; app_cursor_visible(a); return 3; }
        if (n >= 3 && buf[2] == 'F') {
            uint64_t t = app_total(a);
            if (t) a->cursor = t - 1;
            app_cursor_visible(a);
            return 3;
        }
        return n; /* unknown sequence: swallow */
    }
    switch (c) {
    case 'q': ui->running = 0; break;
    case ' ':
        a->playing = !a->playing;
        if (a->playing) {
            uint64_t span = a->spc * (uint64_t)a->cols;
            a->play_rate = span > 0 ? span / 5.0 : 10.0;
            if (a->playhead >= app_total(a) - 1) a->playhead = 0;
            a->cursor = a->playhead;
        }
        break;
    case 'n': case ']': {
        uint64_t b;
        if (app_next_boundary(a, a->cursor, +1, &b)) a->cursor = b;
        app_cursor_visible(a);
        break;
    }
    case 'p': case '[': {
        uint64_t b;
        if (app_next_boundary(a, a->cursor, -1, &b)) a->cursor = b;
        app_cursor_visible(a);
        break;
    }
    case '+': case '=': zoom(a, +1); break;
    case '-': case '_': zoom(a, -1); break;
    case '0': fit_all(a); break;
    case 'c': prompt_start(ui, PR_CHANNEL); break;
    case 'l': prompt_start(ui, PR_LIMIT); break;
    case 'a':
        if (ui->alarm.armed) alarm_disarm(&ui->alarm);
        else alarm_config(&ui->alarm, ui->alarm.channel, ui->alarm.limit, 1);
        break;
    case 'b': alarm_audition(&ui->alarm); break;
    case 'r': run_rehearsal(ui); break;
    }
    return 1;
}

/* ---------- main loop ---------- */

int ui_run(int data_fd)
{
    Ui ui;
    memset(&ui, 0, sizeof ui);
    ui.data_fd = data_fd;
    ui.running = 1;
    app_init(&ui.app);
    parser_init(&ui.parser);
    ui.parser.on_segment_begin = on_begin;
    ui.parser.on_segment_end = on_end;
    ui.parser.on_sample = on_sample;
    ui.parser.ctx = &ui;
    alarm_init(&ui.alarm);
    ui.alarm.on_event = on_alarm;
    ui.alarm.ctx = &ui;
    ui.alarm.channel = TAPE_CHANNEL;
    if (data_fd >= 0) alarm_config(&ui.alarm, TAPE_CHANNEL, 1.0, 1);

    ui.key_fd = isatty(STDIN_FILENO) ? STDIN_FILENO : open("/dev/tty", O_RDONLY);
    if (ui.key_fd < 0) {
        fprintf(stderr, "无法打开终端进行交互\n");
        return 2;
    }
    if (term_setup(&ui) != 0) {
        fprintf(stderr, "终端初始化失败\n");
        return 2;
    }

    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    if (data_fd < 0) {
        /* built-in tape: parse it all up front */
        size_t len;
        const uint8_t *t = tape_bytes(&len);
        parser_feed(&ui.parser, t, len);
    } else {
        fcntl(data_fd, F_SETFL, fcntl(data_fd, F_GETFL) | O_NONBLOCK);
    }
    fit_all(&ui.app);

    Out o = { malloc(1 << 16), 0, 1 << 16 };
    char keys[256];

    while (ui.running && !g_quit) {
        term_size(&ui);
        struct pollfd pfds[2];
        pfds[0].fd = ui.key_fd;
        pfds[0].events = POLLIN;
        int nfds = 1;
        if (ui.data_fd >= 0) {
            pfds[1].fd = ui.data_fd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int pr = poll(pfds, (nfds_t)nfds, 50);
        if (pr > 0) {
            if (pfds[0].revents & POLLIN) {
                int n = (int)read(ui.key_fd, keys, sizeof keys);
                int i = 0;
                while (i < n) i += handle_input(&ui, keys + i, n - i);
            }
            if (ui.data_fd >= 0 && (pfds[1].revents & (POLLIN | POLLHUP))) {
                uint8_t buf[65536];
                ssize_t n = read(ui.data_fd, buf, sizeof buf);
                if (n > 0)
                    parser_feed(&ui.parser, buf, (size_t)n);
                else {
                    close(ui.data_fd);
                    ui.data_fd = -1;
                }
            }
        }
        app_play_tick(&ui.app, 0.05);
        o.len = 0;
        render(&ui, &o);
        write(STDOUT_FILENO, o.buf, o.len);
    }

    free(o.buf);
    term_restore(&ui);
    app_free(&ui.app);
    return 0;
}
