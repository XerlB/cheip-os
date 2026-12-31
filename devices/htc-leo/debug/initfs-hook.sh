#!/bin/sh
# DEBUG ONLY (used by the plain-postmarketOS debug workflow htc-leo-image.yml,
# which copies it over device-htc-leo/initfs-hook.sh). Not in a Cheip OS image.
# Was: remove once USB networking works: the phone has no keyboard and no
# network yet, so copy the kernel log and some system state to the boot
# partition (folder dbg/), to read on the PC. Runs in the background so the
# boot goes on; saves again a few times because the phone is switched off by
# hand at any moment. The second part shows the useful lines on the screen,
# page after page, to be photographed (works even if the kernel cannot see
# the card).
(
	mkdir -p /tmp/espdbg
	for wait in 5 12 20 30 45 60 90 120 180 300; do
		sleep "$wait"
		dev=$(blkid | grep 'LABEL="pmOS_boot"' | cut -d: -f1 | head -n 1)
		[ -n "$dev" ] || continue
		mount -t vfat -o rw "$dev" /tmp/espdbg 2>/dev/null || continue
		mkdir -p /tmp/espdbg/dbg
		o=/tmp/espdbg/dbg
		dmesg >"$o/dmesg.txt" 2>&1
		sync
		{
			echo "saved after ${wait}s sleep, uptime: $(cat /proc/uptime)"
			echo "== cmdline"; cat /proc/cmdline
			echo "== deferred probes"
			mount -t debugfs none /sys/kernel/debug 2>/dev/null
			cat /sys/kernel/debug/devices_deferred 2>&1
			echo "== udc / ulpi / chipidea"
			ls -l /sys/class/udc /sys/bus/ulpi/devices 2>&1
			ls -l /sys/bus/platform/drivers/ci_hdrc_msm 2>&1
			echo "== chipidea debugfs"
			for f in role device registers otg; do
				echo "-- ci_hdrc.0/$f"; cat /sys/kernel/debug/ci_hdrc.0/$f 2>&1 | head -n 60
			done
						echo "-- udc"
			for f in /sys/class/udc/*/*; do [ -f "$f" ] && echo "${f##*/}: $(cat "$f" 2>&1 | head -n 1)"; done
			cat /sys/kernel/config/usb_gadget/g1/UDC 2>&1
			echo "-- usb0"; cat /sys/class/net/usb0/operstate /sys/class/net/usb0/carrier 2>&1
			echo "-- regulators"
			for r in /sys/class/regulator/*; do echo "${r##*/} $(cat $r/name 2>&1) state=$(cat $r/state 2>&1) uV=$(cat $r/microvolts 2>&1)"; done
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

(
	sleep 25
	cols=$(stty size </dev/tty0 2>/dev/null | cut -d' ' -f2)
	rows=$(stty size </dev/tty0 2>/dev/null | cut -d' ' -f1)
	[ -n "$cols" ] || cols=34
	[ -n "$rows" ] || rows=30
	rows=$((rows - 2))
	mkdir -p /tmp/pg
	{
		echo "== SUMMARY"
		echo "kernel $(uname -r)"
		echo "udc: $(ls /sys/class/udc 2>&1 | tr '\n' ' ')"
		echo "ulpi: $(ls /sys/bus/ulpi/devices 2>&1 | tr '\n' ' ')"
		echo "mmc_host: $(ls /sys/class/mmc_host 2>&1 | tr '\n' ' ')"
		echo "block: $(ls /dev | grep -E '^(mmcblk|sd)' | tr '\n' ' ')"
		echo "ci_hdrc_msm: $(ls /sys/bus/platform/drivers/ci_hdrc_msm 2>&1 | tr '\n' ' ')"
		echo "== DEFERRED"
		mount -t debugfs none /sys/kernel/debug 2>/dev/null
		cat /sys/kernel/debug/devices_deferred 2>&1
		echo "== PSTORE"
		mount -t pstore pstore /sys/fs/pstore 2>/dev/null
		ls /sys/fs/pstore 2>&1 | head -n 5
		echo "== DBG (usb regs)"
		dmesg | grep "DBG usbcmd" | sed "s/.*DBG //" | tail -n 5
		echo "== PCOM"
		dmesg | grep -E 'proc_comm|pcom' | grep -v 'Registering clock' | head -n 15
		echo "== USB"
		dmesg | grep -iE 'ci_hdrc|chipidea|ulpi|usb-hs|usb_hs|pcom|proc_comm|udc|gadget|usb|msm_hsusb' | grep -viE 'Registering clock|Failed to disable clock|registered new|Kernel command line|dyndbg' | head -n 40
		echo "== SD/MMC"
		dmesg | grep -iE 'mmc|mmci|sdcc|adm|dml|amba' | grep -viE 'Kernel command line|dyndbg' | head -n 20
		echo "== ERRORS"
		dmesg | grep -iE 'fail|error|unable|cannot|can.t|warn|oops|timeout|defer' | grep -viE 'Failed to disable clock|Kernel command line|dyndbg|regulatory' | head -n 40
	} 2>&1 | sed 's/^\[ *\([0-9]*\)\.[0-9]*\] /\1 /' | fold -s -w "$cols" >/tmp/pg/all
	total=$(wc -l </tmp/pg/all)
	pages=$(( (total + rows - 1) / rows ))
	while :; do
		p=1
		while [ "$p" -le "$pages" ]; do
			s=$(( (p - 1) * rows + 1 ))
			e=$(( p * rows ))
			{
				printf '\033[H\033[2J'
				echo "PAGE $p/$pages up $(cut -d. -f1 /proc/uptime)s"
				sed -n "${s},${e}p" /tmp/pg/all
			} >/dev/tty0
			sleep 20
			p=$((p + 1))
		done
	done
) >/dev/null 2>&1 &
