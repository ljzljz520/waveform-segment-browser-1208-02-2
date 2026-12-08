#!/usr/bin/env bash
# 双进程管道基准: source 生成流 | ingest 解析, 模拟双核分工。
# 采样整个进程树的 VmRSS, 以启动初期(空台)为基线, 校验增量 < 96 MiB 且不丢点。
# 用法: DURATION=600 RATE=40000 ./scripts/perf_tree.sh
set -u
cd "$(dirname "$0")/.."

RATE=${RATE:-40000}
DURATION=${DURATION:-600}
LIMIT_KIB=$((96 * 1024))
EXPECT=$((RATE * DURATION))

# 限定双核运行
PIN=""
if command -v taskset >/dev/null 2>&1; then
    PIN="taskset -c 0,1"
fi

OUT=/tmp/wb_ingest.$$.out
trap 'rm -f "$OUT"' EXIT

$PIN ./wavebrowse source --rate "$RATE" --duration "$DURATION" | \
    $PIN ./wavebrowse ingest --expect "$EXPECT" > "$OUT" 2>&1 &
ING_PID=$!        # 管道末进程
sleep 0.3
# 另一个子进程即 source
SRC_PID=$(ps -o pid= --ppid $$ | tr -d ' ' | grep -v "^${ING_PID}$" | head -1)

rss_of() { awk '/^VmRSS:/ {print $2}' "/proc/$1/status" 2>/dev/null || echo 0; }

sleep 1
BASE=$(( $(rss_of "$SRC_PID") + $(rss_of "$ING_PID") ))
PEAK=$BASE

while kill -0 "$ING_PID" 2>/dev/null; do
    CUR=$(( $(rss_of "$SRC_PID") + $(rss_of "$ING_PID") ))
    [ "$CUR" -gt "$PEAK" ] && PEAK=$CUR
    sleep 1
done
wait "$ING_PID"
STATUS=$?

DELTA=$((PEAK - BASE))
echo "rate=$RATE duration=${DURATION}s expect=$EXPECT"
echo "tree_rss_baseline_kib=$BASE"
echo "tree_rss_peak_kib=$PEAK"
echo "tree_rss_delta_kib=$DELTA"
cat "$OUT"

if [ "$STATUS" -ne 0 ]; then echo "FAIL: ingest 退出码 $STATUS"; exit 1; fi
if [ "$DELTA" -ge "$LIMIT_KIB" ]; then
    echo "FAIL: 进程树 RSS 增量 $((DELTA / 1024)) MiB >= 96 MiB"
    exit 1
fi
echo "PASS: 进程树 RSS 增量 $((DELTA / 1024)) MiB < 96 MiB, 无丢点"
