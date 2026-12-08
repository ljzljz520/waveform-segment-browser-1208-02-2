#include "tape.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int cmd_selftest(void);
int cmd_verify(void);
int cmd_perf(uint64_t rate, uint64_t duration);
int cmd_source(uint64_t rate, uint64_t duration);
int cmd_ingest(uint64_t expect);
int cmd_alarm(int argc, char **argv);
int ui_run(int data_fd);

static uint64_t arg_u64(const char *name, const char *val)
{
    char *end = NULL;
    uint64_t v = strtoull(val, &end, 10);
    if (!end || *end) {
        fprintf(stderr, "无效的 %s: %s\n", name, val);
        exit(2);
    }
    return v;
}

static int usage(void)
{
    printf(
        "wavebrowse — 逐段播放采样记录的波形浏览器\n"
        "用法:\n"
        "  wavebrowse                 交互浏览内置双段试带 (stdin 为管道时改为实时读流)\n"
        "  wavebrowse ui --file F     浏览记录文件\n"
        "  wavebrowse ui --stdin      实时浏览 stdin 字节流\n"
        "  wavebrowse verify          解析内置试带, 打印两段读数并对照标定\n"
        "  wavebrowse selftest        全部正确性测试 (每个断点切开再续 + 逐字节)\n"
        "  wavebrowse tape            输出内置试带字节到 stdout\n"
        "  wavebrowse source --rate R --duration S   生成测试流到 stdout\n"
        "  wavebrowse ingest [--expect N]            从 stdin 解析并核对点数\n"
        "  wavebrowse alarm --channel C --limit L (--stdin|--file F|--tape)\n"
        "                      [--rehearsal] [--audition]  现场报警/静默排练\n"
        "  wavebrowse perf [--rate R] [--duration S] 双线程持续输入基准 (默认 40000点/秒 600秒)\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        if (isatty(STDIN_FILENO)) return ui_run(-1);
        return ui_run(STDIN_FILENO);
    }
    const char *cmd = argv[1];

    if (!strcmp(cmd, "help") || !strcmp(cmd, "--help") || !strcmp(cmd, "-h"))
        return usage();

    if (!strcmp(cmd, "ui")) {
        int fd = -1;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--file") && i + 1 < argc) {
                FILE *f = fopen(argv[++i], "rb");
                if (!f) { perror("open"); return 2; }
                fd = fileno(f);
            } else if (!strcmp(argv[i], "--stdin")) {
                fd = STDIN_FILENO;
            } else if (!strcmp(argv[i], "--tape")) {
                fd = -1;
            } else {
                fprintf(stderr, "未知参数: %s\n", argv[i]);
                return 2;
            }
        }
        return ui_run(fd);
    }

    if (!strcmp(cmd, "verify"))   return cmd_verify();
    if (!strcmp(cmd, "selftest")) return cmd_selftest();

    if (!strcmp(cmd, "tape")) {
        size_t len;
        const uint8_t *t = tape_bytes(&len);
        fwrite(t, 1, len, stdout);
        return 0;
    }

    if (!strcmp(cmd, "source") || !strcmp(cmd, "perf")) {
        uint64_t rate = 40000, dur = 600;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--rate") && i + 1 < argc)
                rate = arg_u64("--rate", argv[++i]);
            else if (!strcmp(argv[i], "--duration") && i + 1 < argc)
                dur = arg_u64("--duration", argv[++i]);
            else {
                fprintf(stderr, "未知参数: %s\n", argv[i]);
                return 2;
            }
        }
        return cmd[0] == 's' ? cmd_source(rate, dur) : cmd_perf(rate, dur);
    }

    if (!strcmp(cmd, "ingest")) {
        uint64_t expect = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--expect") && i + 1 < argc)
                expect = arg_u64("--expect", argv[++i]);
            else {
                fprintf(stderr, "未知参数: %s\n", argv[i]);
                return 2;
            }
        }
        return cmd_ingest(expect);
    }

    if (!strcmp(cmd, "alarm"))
        return cmd_alarm(argc, argv);

    fprintf(stderr, "未知命令: %s\n", cmd);
    return usage(), 2;
}
