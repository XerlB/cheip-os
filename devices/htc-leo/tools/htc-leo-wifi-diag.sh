#!/bin/sh
# HTC HD2: read-only snapshot of everything the Wi-Fi first-start analysis
# needs (devices/htc-leo/WIFI.md, "Experiments"). Run it ON THE PHONE, as root,
# right after a boot where wlan0 did not come up and BEFORE anything is
# reloaded:
#
#   ssh cheip@172.16.42.1 'sudo sh -s' < devices/htc-leo/tools/htc-leo-wifi-diag.sh > diag-$(date +%H%M).txt
#
# It writes nothing, unloads nothing, sends nothing to the chip. It reads
# dmesg, /proc, /sys, debugfs and (when a devmem tool exists) five registers of
# the GPIO block of the TLMM (reads only; the live reads of 23-27 December used
# the same registers). No file contents of the firmware or nvram are printed,
# only their names.

say() { printf '\n=== %s\n' "$*"; }
rd() { [ -r "$1" ] && { printf '%s: ' "$1"; cat "$1" 2>&1; }; }

say "phone"
cat /proc/device-tree/model 2>/dev/null; echo
uname -a
cat /proc/uptime

say "dmesg: Wi-Fi, SDIO hosts, proc_comm, clocks (with time stamps)"
dmesg | grep -i -E 'brcm|bcm4329|mmc[0-9]|a0300000|a0400000|sdio|proc_comm|pcom|clock id|Failed to (en|dis)able|wlan|cfg80211|sirc|pinctrl' | tail -n 150

say "brcmfmac module parameters (ctl_poll_ms and ht_pend exist only with patch 0013)"
for f in /sys/module/brcmfmac/parameters/*; do rd "$f"; done
ls /sys/module/brcmfmac 2>&1 | head -3
lsmod | grep -E 'brcm|cfg80211'

say "interrupt counters now and 3 s later (brcmf_oob_intr must grow when the chip talks)"
grep -i -E 'brcmf|a0300000|a0400000|mmc|gpio|sirc|cascade' /proc/interrupts
sleep 3
echo "--- +3 s"
grep -i -E 'brcmf|a0300000|a0400000|mmc|gpio|sirc|cascade' /proc/interrupts

say "gpio lines 129 (WL_REG_ON) and 152 (host wake) as the kernel sees them"
if [ -r /sys/kernel/debug/gpio ]; then
	grep -E 'gpio-(128|129|146|152) ' /sys/kernel/debug/gpio
else
	echo "debugfs gpio not readable (mount -t debugfs none /sys/kernel/debug ?)"
fi

say "TLMM GPIO registers (bank 122-152, base 0xa9000800), read only"
DM=
if command -v devmem >/dev/null 2>&1; then DM=devmem
elif busybox devmem 2>&1 | grep -qi usage; then DM="busybox devmem"
elif [ -x /boot/tools/devmem ]; then DM=/boot/tools/devmem
fi
if [ -n "$DM" ]; then
	reg() { v=$($DM "$2" 32 2>/dev/null) || v=0; echo "$1 ($2) = $v"; }
	bit() { printf '   %s bit %s = %s\n' "$1" "$2" "$(( ($3 >> $2) & 1 ))"; }
	for r in "in:0xa9000864" "status:0xa9000904" "enable:0xa90008c4" "edge:0xa9000884" "pos:0xa90008a4" "out:0xa9000814" "oe:0xa9000834"; do
		n=${r%%:*}; a=${r#*:}
		v=$($DM "$a" 32 2>/dev/null) || v=0
		echo "$n ($a) = $v"
		bit "GPIO152" 30 "$v"
		bit "GPIO129" 7 "$v"
	done
	echo "reading for GPIO152: in=1 line high (asserted for a high-level chip); status=1 TLMM latched it;"
	echo "enable=1 interrupt armed; edge=0 level mode; pos=1 high. out/oe bit 7 = WL_REG_ON driver."
else
	echo "no devmem tool found (ESP /tools has one: copy it to the phone, or skip this block)"
fi

say "runtime PM of the two SDCC hosts (control=on means never suspended)"
for h in a0300000.mmc a0400000.mmc; do
	d=/sys/bus/amba/devices/$h
	[ -d "$d" ] || continue
	echo "-- $h"
	for f in control runtime_status runtime_active_time runtime_suspended_time autosuspend_delay_ms; do rd "$d/power/$f"; done
done

say "mmc hosts: bus settings seen by the core (debugfs)"
for d in /sys/kernel/debug/mmc[0-9]*; do
	[ -d "$d" ] || continue
	echo "-- $d"
	rd "$d/ios"
	rd "$d/clock"
done
for d in /sys/class/mmc_host/mmc*; do
	[ -d "$d" ] || continue
	echo "$d -> $(readlink -f "$d/device")"
done

say "brcmfmac debugfs (only present when the driver started)"
ls /sys/kernel/debug/brcmfmac 2>&1 | head -3
for f in /sys/kernel/debug/brcmfmac/*/counters /sys/kernel/debug/brcmfmac/*/revinfo; do
	[ -r "$f" ] && { echo "-- $f"; cat "$f"; }
done

say "network and rfkill"
ls /sys/class/net
command -v rfkill >/dev/null 2>&1 && rfkill list 2>&1 | head -8

say "firmware files present (names only)"
ls -l /lib/firmware/brcm/ 2>/dev/null | grep -E '4329|htc' | awk '{print $5, $9}'

say "done (nothing was changed)"
