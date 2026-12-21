#!/bin/bash
# Deploy ADSP firmware overlay to sda35 and extract stock vendor firmware/configs
# Run on host while the phone is in TWRP (adb available).
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OVERLAY="$ROOT/out/rootfs-overlay.tar.gz"
OUTDIR="$ROOT/.cache/stock-vendor"
ADB="${ADB:-adb}"

run() { "$ADB" shell "$@"; }

echo "== adb devices =="
"$ADB" devices
if ! "$ADB" get-state >/dev/null 2>&1; then
  echo "ERROR: no adb device"; exit 1
fi

echo "== mount sda35 =="
run "mkdir -p /tmp/win /mnt/vendor"
run "mountpoint -q /tmp/win || mount /dev/block/sda35 /tmp/win"
run "mountpoint -q /tmp/win" || { echo "ERROR: sda35 mount failed"; exit 1; }

echo "== deploy overlay =="
"$ADB" shell -T 'tar -xzf - -C /tmp/win' < "$OVERLAY" || { echo "ERROR: overlay extract failed"; exit 1; }
run "ls -la /tmp/win/lib/firmware/qcom/sm8350/xiaomi/odin/"

echo "== mount vendor_a =="
if ! run "mountpoint -q /mnt/vendor"; then
  run "mount -t erofs -o ro /dev/block/mapper/vendor_a /mnt/vendor || mount -t erofs -o ro /dev/block/by-name/vendor_a /mnt/vendor || true"
fi
run "mountpoint -q /mnt/vendor && echo VENDOR_MOUNTED || echo VENDOR_NOT_MOUNTED"
run "ls /mnt/vendor 2>/dev/null | head -20"
run "ls -la /mnt/vendor/firmware 2>/dev/null | head -30"

mkdir -p "$OUTDIR"
echo "== list candidate vendor firmware =="
run "find /mnt/vendor/firmware -maxdepth 3 -type f 2>/dev/null" > "$OUTDIR/vendor-fw-list.txt" || true
wc -l "$OUTDIR/vendor-fw-list.txt"
grep -iE 'wcn|qca|hpbt|hpnv|board-2|amss|m3|regdb|adsp|adspr|batt|wlan|bt' "$OUTDIR/vendor-fw-list.txt" | head -60

echo "== tar candidate vendor firmware to host =="
TARLIST=$(grep -iE 'wcn|qca|hpbt|hpnv|board-2|amss|m3|regdb|adsp|adspr|batt|wlan|bt' "$OUTDIR/vendor-fw-list.txt" | sed 's#^/mnt/vendor/##')
if [ -n "$TARLIST" ]; then
  printf '%s\n' "$TARLIST" > "$OUTDIR/vendor-fw-files.txt"
  "$ADB" shell -T 'cd /mnt/vendor && tar -cf - -T -' < "$OUTDIR/vendor-fw-files.txt" | tar -xf - -C "$OUTDIR" || echo "WARN: firmware tar failed"
fi

echo "== audio configs =="
run "find /mnt/vendor/etc /mnt/vendor/lib64 /mnt/vendor/lib -maxdepth 3 \( -iname '*mixer*' -o -iname '*audio*' -o -iname '*ucm*' -o -iname '*wcd*' \) 2>/dev/null" > "$OUTDIR/vendor-audio-list.txt" || true
head -60 "$OUTDIR/vendor-audio-list.txt"

run "sync; umount /mnt/vendor 2>/dev/null; umount /tmp/win 2>/dev/null; echo UNMOUNTED"
echo "DONE"
