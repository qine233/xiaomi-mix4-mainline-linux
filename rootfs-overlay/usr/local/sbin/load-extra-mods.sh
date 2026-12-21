#!/bin/sh
set -e
M=/lib/modules/7.3.10
for m in nfc nci nxp-nci nxp-nci_i2c fastrpc led-class-flash leds-qcom-flash qcom-pm8008 qcom-pm8008-regulator; do
    key=$(echo "$m" | tr '-' '_')
    if grep -q "^$key " /proc/modules; then
        continue
    fi
    if [ -f "$M/$m.ko" ]; then
        /usr/sbin/insmod "$M/$m.ko" || true
    fi
done
