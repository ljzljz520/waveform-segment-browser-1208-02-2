/* alarm: headless over-limit pass over a stream or the built-in tape.
 *
 *   wavebrowse alarm [--channel C] [--limit L] [--rehearsal]
 *                    (--stdin | --file F | --tape) [--audition]
 *
 * Live mode (default) sounds the bell (BEL, 0x07) on each confirmed
 * event; --rehearsal runs the identical detection on an old record but
 * suppresses every bell.  Each confirmed event prints one receipt
 * locating the third over-limit sample.  --audition rings once up front.
 */
#include "alarm.h"
#include "format.h"
#include "parser.h"
#include "tape.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_bells;

static void on_alarm(void *ctx, const AlarmEvent *ev)
{
    (void)ctx;
    if (!ev) {                 /* audition */
        fputc('\a', stdout);
        fflush(stdout);
        g_bells++;
        return;
    }
    if (ev->live) {
        fputc('\a', stdout);
        fflush(stdout);
        g_bells++;
    }
    printf("%s 回执#%u 通道=%u 限值=%g 第三点序号=%llu 时间=%lld 值=%.6g "
           "起点序号=%llu 跨传输=%d\n",
           ev->live ? "现场" : "排练", ev->id, (unsigned)ev->channel,
           ev->limit, (unsigned long long)ev->third_global,
           (long long)ev->third_ns, ev->third_value,
           (unsigned long long)ev->start_global, ev->transmissions);
}

static uint64_t arg_num_u(const char *name, const char *val)
{
    char *end = NULL;
    unsigned long long v = strtoull(val, &end, 10);
    if (!end || *end) {
        fprintf(stderr, "无效的 %s: %s\n", name, val);
        exit(2);
    }
    return (uint64_t)v;
}

static double arg_num_d(const char *name, const char *val)
{
    char *end = NULL;
    double v = strtod(val, &end);
    if (!end || *end) {
        fprintf(stderr, "无效的 %s: %s\n", name, val);
        exit(2);
    }
    return v;
}

int cmd_alarm(int argc, char **argv)
{
    uint16_t channel = TAPE_CHANNEL;
    double limit = 1.0;
    int live = 1, audition = 0, use_tape = 0, use_stdin = 0;
    const char *file = NULL;

    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--channel") && i + 1 < argc)
            channel = (uint16_t)arg_num_u("--channel", argv[++i]);
        else if (!strcmp(argv[i], "--limit") && i + 1 < argc)
            limit = arg_num_d("--limit", argv[++i]);
        else if (!strcmp(argv[i], "--rehearsal"))
            live = 0;
        else if (!strcmp(argv[i], "--audition"))
            audition = 1;
        else if (!strcmp(argv[i], "--tape"))
            use_tape = 1;
        else if (!strcmp(argv[i], "--stdin"))
            use_stdin = 1;
        else if (!strcmp(argv[i], "--file") && i + 1 < argc)
            file = argv[++i];
        else {
            fprintf(stderr, "未知参数: %s\n", argv[i]);
            return 2;
        }
    }
    if (use_tape + use_stdin + (file != NULL) != 1) {
        fprintf(stderr, "需且仅需指定 --stdin / --file / --tape 之一\n");
        return 2;
    }

    AlarmEngine eng;
    alarm_init(&eng);
    eng.on_event = on_alarm;
    alarm_config(&eng, channel, limit, live);

    Parser p;
    parser_init(&p);
    p.on_sample = alarm_parser_sample;
    p.ctx = &eng;

    if (audition) alarm_audition(&eng);

    if (use_tape) {
        size_t len;
        const uint8_t *t = tape_bytes(&len);
        if (parser_feed(&p, t, len) != 0) {
            fprintf(stderr, "stream desync\n");
            return 3;
        }
    } else {
        int fd = use_stdin ? STDIN_FILENO : open(file, O_RDONLY);
        if (fd < 0) { perror("open"); return 2; }
        uint8_t buf[65536];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0)
            if (parser_feed(&p, buf, (size_t)n) != 0) {
                fprintf(stderr, "stream desync\n");
                return 3;
            }
        if (!use_stdin) close(fd);
    }

    printf("汇总 模式=%s 通道=%u 限值=%g 事件=%zu 响铃=%d 样点=%llu\n",
           live ? "现场" : "排练", (unsigned)channel, limit,
           eng.events, g_bells, (unsigned long long)p.total_samples);
    return 0;
}
