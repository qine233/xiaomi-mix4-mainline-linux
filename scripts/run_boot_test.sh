#!/bin/zsh
# RAM-boot a packed image with fastboot, wait for the test to finish/reset into
# TWRP, then pull the kernel log written by /init from logfs if present.
set -u
DEV=${DEV:-11b5d7c3}
IMG=${1:?usage: run_boot_test.sh <boot.img>}
ROOT=/Users/zhouzhou/.gemini/antigravity/scratch/linux-odin
OUTDIR=$ROOT/out/logs
mkdir -p "$OUTDIR"

echo "== ensuring device is in TWRP/recovery"
if adb -s "$DEV" get-state 2>/dev/null | grep -q recovery; then
	:
elif fastboot devices 2>/dev/null | grep -q "$DEV"; then
	echo "device in fastboot; will boot image directly"
else
	echo "waiting for device..."
	for i in $(seq 1 45); do
		st=$(adb -s "$DEV" get-state 2>/dev/null)
		[ "$st" = "recovery" ] && break
		sleep 1
	done
fi

if adb -s "$DEV" get-state 2>/dev/null | grep -q recovery; then
	adb -s "$DEV" shell 'umount /tmp/lf 2>/dev/null; reboot bootloader' 2>/dev/null
	sleep 4
fi
fastboot -s "$DEV" devices

echo "== fastboot boot $IMG"
fastboot -s "$DEV" boot "$IMG" 2>&1
t0=$(date +%s)

echo "== waiting for USB gadget / kernel activity (up to 35s)"
for i in $(seq 1 70); do
	devs=$(ls /dev/cu.usbmodem* /dev/tty.usbmodem* 2>/dev/null | tr '\n' ' ')
	[ -n "$devs" ] && echo "usb serial appeared at +$(( $(date +%s) - t0 ))s: $devs"
	[ -n "$devs" ] && break
	sleep 0.5
done

# Wait for device to reset into TWRP (init script sleeps 30s then reboot -f).
echo "== waiting for TWRP return (up to 90s)"
for i in $(seq 1 180); do
	st=$(adb -s "$DEV" get-state 2>/dev/null)
	if [ "$st" = "recovery" ]; then
		echo "TWRP back at +$(( $(date +%s) - t0 ))s"
		break
	fi
	sleep 0.5
done

adb -s "$DEV" shell 'mkdir -p /tmp/lf; umount /tmp/lf 2>/dev/null; mount -t vfat -o ro /dev/block/by-name/logfs /tmp/lf' >/dev/null 2>&1
stamp=$(date +%Y%m%d-%H%M%S)
adb -s "$DEV" pull /tmp/lf/kernel-bringup.log "$OUTDIR/kernel-bringup-$stamp.log" 2>&1 | tail -2
for f in drm-kms.log clk-display.log interrupts.log pinctrl.log dmesg-full.log dri-files.log; do
	adb -s "$DEV" pull /tmp/lf/$f "$OUTDIR/${f%.log}-$stamp.log" >/dev/null 2>&1
done
adb -s "$DEV" pull /tmp/lf/UefiLog0.txt "$OUTDIR/UefiLog0-$stamp.txt" >/dev/null 2>&1
adb -s "$DEV" pull /tmp/lf/UefiLog1.txt "$OUTDIR/UefiLog1-$stamp.txt" >/dev/null 2>&1
adb -s "$DEV" pull /tmp/lf/UefiLog2.txt "$OUTDIR/UefiLog2-$stamp.txt" >/dev/null 2>&1
adb -s "$DEV" pull /tmp/lf/UefiLog3.txt "$OUTDIR/UefiLog3-$stamp.txt" >/dev/null 2>&1
adb -s "$DEV" pull /tmp/lf/UefiLog4.txt "$OUTDIR/UefiLog4-$stamp.txt" >/dev/null 2>&1
ls -la "$OUTDIR" | tail -8
