#!/bin/sh
# 嵌入式 Linux 进程资源监控与拷机脚本（兼容 BusyBox /bin/sh）
# 用法: ./benchmark_monitor.sh [总时长秒=60] [采样间隔秒=5]

DURATION="${1:-60}"
INTERVAL="${2:-5}"
OUT_CSV="/tmp/imx6-edge-gw-bench.csv"

PID=""
if [ -f /tmp/imx6-edge-gw.pid ]; then
    PID=$(cat /tmp/imx6-edge-gw.pid)
fi
if [ -z "$PID" ] || [ ! -d "/proc/$PID" ]; then
    PID=$(pidof imx6-edge-gw 2>/dev/null | awk '{print $1}')
fi

if [ -z "$PID" ] || [ ! -d "/proc/$PID" ]; then
    echo "[ERR] imx6-edge-gw is not running! Start it via start_gw.sh first."
    exit 1
fi

get_cpu_ticks() {
    sed 's/^.*) //' "/proc/$1/stat" 2>/dev/null | awk '{print $12 + $13}'
}

get_rss_kb() {
    awk '/^VmRSS:/ {print $2}' "/proc/$1/status" 2>/dev/null
}

get_threads() {
    awk '/^Threads:/ {print $2}' "/proc/$1/status" 2>/dev/null
}

get_fds() {
    ls "/proc/$1/fd" 2>/dev/null | wc -l
}

echo "timestamp,elapsed_s,pid,cpu_pct,vmrss_kb,fd_count,threads" > "$OUT_CSV"
echo "[BENCH] Monitoring PID=$PID for ${DURATION}s (interval=${INTERVAL}s) -> $OUT_CSV"
printf "%-19s | %6s | %7s | %9s | %4s | %7s\n" "Timestamp" "Elap(s)" "CPU(%)" "VmRSS(KB)" "FDs" "Threads"
echo "--------------------+--------+---------+-----------+------+--------"

PREV_TICKS=$(get_cpu_ticks "$PID")
ELAPSED=0
SAMPLES=0
SUM_CPU="0"
MAX_CPU="0"
RSS_START=""
RSS_END=""
RSS_MAX=0
FD_START=""
FD_END=""
TH_LAST=""

while [ "$ELAPSED" -lt "$DURATION" ]; do
    sleep "$INTERVAL"
    if [ ! -d "/proc/$PID" ]; then
        echo "[ERR] Process PID=$PID exited during benchmark!"
        exit 1
    fi

    ELAPSED=$((ELAPSED + INTERVAL))
    CUR_TICKS=$(get_cpu_ticks "$PID")
    DELTA=$((CUR_TICKS - PREV_TICKS))
    PREV_TICKS="$CUR_TICKS"

    # ARM Linux USER_HZ=100 -> cpu_pct = delta_ticks / interval_sec
    CPU_PCT=$(awk -v d="$DELTA" -v dt="$INTERVAL" 'BEGIN { printf "%.2f", (d / dt) }')
    RSS_KB=$(get_rss_kb "$PID")
    FDS=$(get_fds "$PID")
    TH=$(get_threads "$PID")
    TS=$(date '+%F %T')

    echo "${TS},${ELAPSED},${PID},${CPU_PCT},${RSS_KB},${FDS},${TH}" >> "$OUT_CSV"
    printf "%-19s | %6d | %6s%% | %9d | %4d | %7d\n" "$TS" "$ELAPSED" "$CPU_PCT" "$RSS_KB" "$FDS" "$TH"

    SAMPLES=$((SAMPLES + 1))
    SUM_CPU=$(awk -v s="$SUM_CPU" -v c="$CPU_PCT" 'BEGIN { printf "%.4f", s + c }')
    MAX_CPU=$(awk -v m="$MAX_CPU" -v c="$CPU_PCT" 'BEGIN { if (c > m) printf "%.2f", c; else printf "%.2f", m }')

    [ -z "$RSS_START" ] && RSS_START="$RSS_KB"
    RSS_END="$RSS_KB"
    [ "$RSS_KB" -gt "$RSS_MAX" ] && RSS_MAX="$RSS_KB"
    [ -z "$FD_START" ] && FD_START="$FDS"
    FD_END="$FDS"
    TH_LAST="$TH"
done

AVG_CPU=$(awk -v s="$SUM_CPU" -v n="$SAMPLES" 'BEGIN { if (n > 0) printf "%.2f", s / n; else print "0.00" }')
RSS_DELTA=$((RSS_END - RSS_START))

echo "==================== BENCHMARK SUMMARY ===================="
echo "Samples    : $SAMPLES (${DURATION}s total)"
echo "CPU (%)    : avg=${AVG_CPU}%  max=${MAX_CPU}%"
echo "VmRSS (KB) : start=${RSS_START}  end=${RSS_END}  max=${RSS_MAX}  delta=${RSS_DELTA} KB"
echo "FD Count   : start=${FD_START}  end=${FD_END}  (delta=$((FD_END - FD_START)))"
echo "Threads    : ${TH_LAST}"
echo "CSV Saved  : $OUT_CSV"
echo "==========================================================="