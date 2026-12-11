#!/bin/sh
set -e

DIR="$(cd "$(dirname "$0")" && pwd)"

# 1. 释放出厂驱动占用的资源（若已解绑则忽略报错）
echo leds > /sys/bus/platform/drivers/leds-gpio/unbind 2>/dev/null || true
echo gpio_keys@0 > /sys/bus/platform/drivers/gpio-keys/unbind 2>/dev/null || true
echo 0-001e > /sys/bus/i2c/drivers/ap3216c/unbind 2>/dev/null || true

# 2. 按顺序幂等加载 4 个核心驱动
for ko in gpio_alarm.ko key_input.ko ap3216c_drv.ko icm20608_drv.ko; do
    mod="${ko%.ko}"
    if lsmod | grep -q "^${mod} "; then
        echo "[SKIP] ${mod} already loaded"
    elif [ -f "${DIR}/${ko}" ]; then
        insmod "${DIR}/${ko}"
        echo "[OK] loaded ${ko}"
    else
        echo "[WARN] missing ${DIR}/${ko}"
    fi
done

echo "=== Loaded Gateway Devices ==="
ls -la /dev/gpio_alarm /dev/gw_ap3216c /dev/gw_icm20608 2>/dev/null || true
grep -A 4 "gw_key_input" /proc/bus/input/devices 2>/dev/null || true