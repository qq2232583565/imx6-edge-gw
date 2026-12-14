#!/bin/sh
# 将 imx6-edge-gw 全家桶永久安装到开发板 eMMC (/opt/edgegw)
# 图标直接注册到出厂桌面【第一页 apk1.cfg】（不翻页），点击进入控制界面启停采集！

NFS_DIR="/mnt/nfs/imx6-edge-gw"
APP_DIR="/opt/edgegw"
LAUNCHER="/opt/ui/src/apps/edgegw"
CFG1="/opt/ui/src/ATK-IMX6U/apk1.cfg"
CFG2="/opt/ui/src/ATK-IMX6U/apk2.cfg"
ENTRY="appicons/3ddashboard.png 边缘网关 edgegw"

for f in imx6-edge-gw imx6-edge-gw-ui gateway.conf gpio_alarm.ko key_input.ko ap3216c_drv.ko icm20608_drv.ko; do
    if [ ! -f "$NFS_DIR/$f" ]; then
        echo "[ERR] Missing $NFS_DIR/$f ! Please copy all files to NFS first."
        exit 1
    fi
done

mkdir -p "$APP_DIR"
cp "$NFS_DIR/imx6-edge-gw" "$APP_DIR/"
cp "$NFS_DIR/imx6-edge-gw-ui" "$APP_DIR/"
cp "$NFS_DIR/gateway.conf" "$APP_DIR/"
cp "$NFS_DIR/gpio_alarm.ko" "$APP_DIR/"
cp "$NFS_DIR/key_input.ko" "$APP_DIR/"
cp "$NFS_DIR/ap3216c_drv.ko" "$APP_DIR/"
cp "$NFS_DIR/icm20608_drv.ko" "$APP_DIR/"
chmod +x "$APP_DIR/imx6-edge-gw" "$APP_DIR/imx6-edge-gw-ui"

# 生成纯本地 eMMC 守护脚本
cat << 'EOF' > "$APP_DIR/start_local_gw.sh"
#!/bin/sh
APP_DIR="/opt/edgegw"
DAEMON_PID="/tmp/imx6-edge-gw-daemon.pid"
CHILD_PID="/tmp/imx6-edge-gw.pid"
RESPAWN_LOG="/tmp/imx6-edge-gw-respawn.log"

if [ -f "$DAEMON_PID" ] && kill -0 "$(cat "$DAEMON_PID")" 2>/dev/null; then
    exit 0
fi

echo $$ > "$DAEMON_PID"
STOP_REQ=0
trap 'STOP_REQ=1; [ -f "$CHILD_PID" ] && kill -TERM "$(cat "$CHILD_PID")" 2>/dev/null' INT TERM

while [ "$STOP_REQ" -eq 0 ]; do
    "$APP_DIR/imx6-edge-gw" --config "$APP_DIR/gateway.conf" >> /tmp/imx6-edge-gw-console.log 2>&1 &
    CPID=$!
    echo "$CPID" > "$CHILD_PID"
    wait "$CPID"
    RC=$?
    rm -f "$CHILD_PID"
    [ "$STOP_REQ" -ne 0 ] || [ "$RC" -eq 0 ] && break
    echo "[$(date '+%F %T')] respawn rc=$RC" >> "$RESPAWN_LOG"
    sleep 2
done
rm -f "$DAEMON_PID" "$CHILD_PID"
EOF
chmod +x "$APP_DIR/start_local_gw.sh"

# 生成给触摸屏 [START] / [STOP] 按钮直接调用的启停控制脚本
cat << 'EOF' > "$APP_DIR/gw_ctl.sh"
#!/bin/sh
APP_DIR="/opt/edgegw"
DAEMON_PID="/tmp/imx6-edge-gw-daemon.pid"
CHILD_PID="/tmp/imx6-edge-gw.pid"

case "$1" in
start)
    if ! lsmod | grep -q "^gpio_alarm "; then
        echo leds > /sys/bus/platform/drivers/leds-gpio/unbind 2>/dev/null
        insmod "$APP_DIR/gpio_alarm.ko" 2>/dev/null
    fi
    if ! lsmod | grep -q "^key_input "; then
        echo gpio_keys@0 > /sys/bus/platform/drivers/gpio-keys/unbind 2>/dev/null
        insmod "$APP_DIR/key_input.ko" 2>/dev/null
    fi
    if ! lsmod | grep -q "^ap3216c_drv "; then
        echo 0-001e > /sys/bus/i2c/drivers/ap3216c/unbind 2>/dev/null
        insmod "$APP_DIR/ap3216c_drv.ko" 2>/dev/null
    fi
    if ! lsmod | grep -q "^icm20608_drv "; then
        insmod "$APP_DIR/icm20608_drv.ko" 2>/dev/null
    fi
    if ! pidof imx6-edge-gw >/dev/null 2>&1; then
        "$APP_DIR/start_local_gw.sh" >/dev/null 2>&1 &
    fi
    ;;
stop)
    if [ -f "$DAEMON_PID" ]; then
        kill -TERM "$(cat "$DAEMON_PID")" 2>/dev/null
    fi
    if [ -f "$CHILD_PID" ]; then
        kill -TERM "$(cat "$CHILD_PID")" 2>/dev/null
    fi
    killall -TERM imx6-edge-gw 2>/dev/null
    rm -f "$DAEMON_PID" "$CHILD_PID" /tmp/imx6-edge-gw.sock
    ;;
esac
EOF
chmod +x "$APP_DIR/gw_ctl.sh"

# 桌面图标直接启动触摸控制界面（由你在界面里按 START / STOP 控制采集！）
cat << 'EOF' > "$LAUNCHER"
#!/bin/sh
exec /opt/edgegw/imx6-edge-gw-ui
EOF
chmod +x "$LAUNCHER"

# 备份原厂 apk1.cfg，并直接加到首页（测试图标旁边，不翻页！）
if [ ! -f "${CFG1}.bak" ]; then
    cp "$CFG1" "${CFG1}.bak"
fi
if ! grep -q " edgegw$" "$CFG1"; then
    printf "%s\n" "$ENTRY" >> "$CFG1"
fi
# 如果之前写进了第 2 页，顺手清理掉防止重复图标
if [ -f "$CFG2" ] && grep -q " edgegw$" "$CFG2"; then
    sed -i '/ edgegw$/d' "$CFG2"
fi

sync
echo "[OK] Installed '边缘网关' right onto Desktop Page 1 (next to 测试)!"
echo "[OK] Tap icon -> control screen -> tap [START] / [STOP] to control collection!"