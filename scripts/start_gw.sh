#!/bin/sh
# imx6-edge-gw 进程守护与自动拉起脚本（兼容板端 BusyBox /bin/sh）

BIN_SRC="/mnt/nfs/imx6-edge-gw/imx6-edge-gw"
CONF_SRC="/mnt/nfs/imx6-edge-gw/gateway.conf"
BIN_RUN="/tmp/imx6-edge-gw"
CONF_RUN="/tmp/gateway.conf"
DAEMON_PID="/tmp/imx6-edge-gw-daemon.pid"
CHILD_PID="/tmp/imx6-edge-gw.pid"
RESPAWN_LOG="/tmp/imx6-edge-gw-respawn.log"

# 避免重复启动多个守护实例
if [ -f "$DAEMON_PID" ]; then
    OLD_PID=$(cat "$DAEMON_PID")
    if kill -0 "$OLD_PID" 2>/dev/null; then
        echo "[SKIP] gateway daemon already running (pid=$OLD_PID)"
        exit 0
    fi
fi

# 拷贝到板子本地 /tmp 运行，断网/拔网线时彻底不受 NFS 影响
if [ -x "$BIN_SRC" ]; then
    cp "$BIN_SRC" "$BIN_RUN"
    chmod +x "$BIN_RUN"
fi
if [ -f "$CONF_SRC" ]; then
    cp "$CONF_SRC" "$CONF_RUN"
fi

if [ ! -x "$BIN_RUN" ]; then
    echo "[ERR] $BIN_RUN not found!"
    exit 1
fi

STOP_REQ=0
on_stop() {
    STOP_REQ=1
    if [ -f "$CHILD_PID" ]; then
        CPID=$(cat "$CHILD_PID")
        kill -TERM "$CPID" 2>/dev/null
    fi
}
trap on_stop INT TERM

echo $$ > "$DAEMON_PID"
echo "[$(date '+%F %T')] [DAEMON] started (pid=$$)" >> "$RESPAWN_LOG"

RESTART_CNT=0
while [ "$STOP_REQ" -eq 0 ]; do
    "$BIN_RUN" --config "$CONF_RUN" >> /tmp/imx6-edge-gw-console.log 2>&1 &
    CPID=$!
    echo "$CPID" > "$CHILD_PID"
    echo "[$(date '+%F %T')] [DAEMON] launched imx6-edge-gw (pid=$CPID, restart=#$RESTART_CNT)" | tee -a "$RESPAWN_LOG"

    wait "$CPID"
    RC=$?
    rm -f "$CHILD_PID"

    if [ "$STOP_REQ" -ne 0 ] || [ "$RC" -eq 0 ]; then
        echo "[$(date '+%F %T')] [DAEMON] imx6-edge-gw exited cleanly (rc=$RC), stopping daemon" | tee -a "$RESPAWN_LOG"
        break
    fi

    RESTART_CNT=$((RESTART_CNT + 1))
    echo "[$(date '+%F %T')] [DAEMON] imx6-edge-gw crashed/killed (rc=$RC), respawning in 2s..." | tee -a "$RESPAWN_LOG"
    sleep 2
done

rm -f "$DAEMON_PID" "$CHILD_PID"