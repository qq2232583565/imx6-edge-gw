#!/bin/sh

for mod in icm20608_drv ap3216c_drv key_input gpio_alarm; do
    if lsmod | grep -q "^${mod} "; then
        rmmod "${mod}" && echo "[OK] unloaded ${mod}"
    else
        echo "[SKIP] ${mod} not loaded"
    fi
done