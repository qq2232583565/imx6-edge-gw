#!/bin/sh
# 优雅停止 imx6-edge-gw 守护脚本与子进程（触发 SIGTERM -> Watchdog Magic Close）

DAEMON_PID="/tmp/imx6-edge-gw-daemon.pid"
CHILD_PID="/tmp/imx6-edge-gw.pid"

if [ -f "$DAEMON_PID" ]; then
    DPID=$(cat "$DAEMON_PID")
    echo "[INFO] stopping daemon pid=$DPID ..."
    kill -TERM "$DPID" 2>/dev/null
    sleep 1
fi

if [ -f "$CHILD_PID" ]; then
    CPID=$(cat "$CHILD_PID")
    kill -TERM "$CPID" 2>/dev/null
    sleep 1
fi

rm -f "$DAEMON_PID" "$CHILD_PID"
echo "[OK] gateway stopped cleanly."