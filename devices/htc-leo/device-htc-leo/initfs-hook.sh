#!/bin/sh
# DEBUG, remove once USB networking works: the phone has no keyboard and no
# network yet, so copy the kernel log and some system state to the boot
# partition (folder dbg/), to read on the PC. Runs in the background so the
# boot goes on; saves again a few times because the phone is switched off by
# hand at any moment.
(
	mkdir -p /tmp/espdbg
	for wait in 5 12 20 30 45 60 90 120 180 300; do
		sleep "$wait"
		dev=$(blkid | grep 'LABEL="pmOS_boot"' | cut -d: -f1 | head -n 1)
		[ -n "$dev" ] || continue
		mount -t vfat -o rw "$dev" /tmp/espdbg 2>/dev/null || continue
		mkdir -p /tmp/espdbg/dbg
		o=/tmp/espdbg/dbg
		{
			echo "saved after ${wait}s sleep, uptime: $(cat /proc/uptime)"
			echo "== cmdline"; cat /proc/cmdline
			echo "== deferred probes"
			mount -t debugfs none /sys/kernel/debug 2>/dev/null
			cat /sys/kernel/debug/devices_deferred 2>&1
			echo "== udc / ulpi / chipidea"
			ls -l /sys/class/udc /sys/bus/ulpi/devices 2>&1
			ls -l /sys/bus/platform/drivers/ci_hdrc_msm 2>&1
			echo "== platform devices and their driver"
			for d in /sys/bus/platform/devices/*; do
				echo "${d##*/} -> $(readlink "$d/driver" 2>/dev/null)"
			done
			echo "== i2c, mmc, input, power, leds, drm, net"
			for c in /sys/bus/i2c/devices /sys/class/mmc_host /sys/class/input /sys/class/power_supply /sys/class/leds /sys/class/drm /sys/class/net /sys/class/backlight; do
				echo "-- $c"; ls "$c" 2>&1
			done
			cat /proc/bus/input/devices 2>&1
			echo "== pstore"; ls -l /sys/fs/pstore 2>&1
			echo "== interrupts"; cat /proc/interrupts
			echo "== iomem"; cat /proc/iomem
			echo "== meminfo"; head -n 8 /proc/meminfo
			echo "== lsmod"; lsmod
		} >"$o/state.txt" 2>&1
		dmesg >"$o/dmesg.txt" 2>&1
		cat /pmOS_init.log >"$o/pmOS_init.log" 2>&1
		sync
		umount /tmp/espdbg
	done
) >/dev/null 2>&1 &
