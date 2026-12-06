#!/bin/sh
# Restart the phone (from our test system or from Android) into fastboot and
# boot an image from RAM. Nothing is written to the phone's storage.
#   phone-boot.sh <boot.img>
set -u
IMG="$1"; HERE="$(cd "$(dirname "$0")" && pwd)"
timeout 20 python3 "$HERE/nsh.py" 'reboot bootloader' >/dev/null 2>&1 || true
for i in $(seq 1 40); do
  adb devices 2>/dev/null | grep -q "device$" && break
  fastboot devices | grep -q fastboot && break
  sleep 3
done
adb devices 2>/dev/null | grep -q "device$" && adb reboot bootloader
for i in $(seq 1 30); do fastboot devices | grep -q fastboot && break; sleep 2; done
fastboot boot "$IMG" 2>&1 | tr '\r' '\n' | tail -1
until ping -c1 -W2 172.16.42.1 >/dev/null 2>&1; do sleep 2; done
sleep 8; echo "phone is up"
