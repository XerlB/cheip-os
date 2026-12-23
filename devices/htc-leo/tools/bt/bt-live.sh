#!/bin/sh
# Bring the HD2 Bluetooth chip up on the NORMAL image and device tree, without a
# reboot, for tests. Run ON THE PHONE as root (busybox sh). Nothing is written
# to the card: the files live in /run (tmpfs).
#
#   sh bt-live.sh up      power the chip, attach it to BlueZ (hci0)
#   sh bt-live.sh raw ... HCI commands by hand, e.g.  raw 01030c00 01011000
#   sh bt-live.sh down    undo everything (chip off, normal driver back)
#
# Needs in $DIR (default /run/bt): hd2btprobe.ko msm_serial_bt.ko bttest
# (build them with build-live.sh on the PC and scp them; the .ko must be built for
# the exact kernel of the image). What it does, step by step:
#   1. hd2btprobe.ko: pins GPIO 43..46 to function 2 (UART1DM) and enables the
#      UART1DM clock, through the modem (what pinctrl/clk would do from the DT).
#   2. unbinds the stock msm_serial from a0200000.serial and loads
#      msm_serial_bt.ko, a copy of it that treats the block as UARTDM v1.3 and
#      sets the UART clock with SEC_SEL_SPEED (the DT/clock fixes of patches
#      0060/0061/0074, but without a reboot). The port is /dev/ttyBTM0.
#   3. bttest power on: BT_REG_ON (GPIO 128) and BT_RST_N (GPIO 146) high, then
#      the line states stay as they are after the program exits.
#   4. btattach -B /dev/ttyBTM0 -P bcm: the kernel's hci_uart/btbcm look for
#      brcm/BCM4329B1.hcd; if the user's file is there it is downloaded.
DIR=${DIR:-/run/bt}
case "$1" in
up)
	cd "$DIR" || exit 1
	chmod +x bttest
	insmod hd2btprobe.ko query=0 || exit 1
	echo a0200000.serial > /sys/bus/platform/drivers/msm_serial/unbind
	insmod msm_serial_bt.ko || exit 1
	echo 2 > /sys/module/hd2btprobe/parameters/speed
	FAST=1 ./bttest power on >/dev/null 2>&1 &
	sleep 2; kill $! 2>/dev/null
	# One HCI Reset by hand first. Attaching BlueZ straight to a freshly powered
	# chip failed 3 times out of 3 (the first command of the kernel, the baud
	# rate command 0xfc18 that btattach's tty speed triggers, got no answer) and
	# left the tty stuck until reboot (btattach in D state inside
	# hci_unregister_dev). It worked once, on a chip that had been reset before.
	# This reset-first order is NOT tested: do it only if a reboot is acceptable.
	./bttest raw -h 01030c00 | tail -n 1
	btattach -B /dev/ttyBTM0 -P bcm -S 115200 >"$DIR/btattach.log" 2>&1 &
	sleep 6
	dmesg | grep -i -E "bluetooth|hci0|BCM" | tail -n 15
	ls /sys/class/bluetooth
	echo "next: rc-service bluetooth start; bluetoothctl power on; bluetoothctl scan on"
	;;
raw)
	shift; cd "$DIR" || exit 1
	pkill btattach 2>/dev/null; sleep 1
	# closing the tty switched the UART clock off: switch it on again, at 7.37 MHz
	echo 1 > /sys/module/hd2btprobe/parameters/cycle
	echo 2 > /sys/module/hd2btprobe/parameters/speed
	./bttest raw -h "$@"
	;;
down)
	cd "$DIR" 2>/dev/null
	rc-service bluetooth stop 2>/dev/null
	pkill btattach 2>/dev/null; sleep 1
	./bttest power off >/dev/null 2>&1 &
	sleep 1; kill $! 2>/dev/null
	rmmod msm_serial_bt
	echo a0200000.serial > /sys/bus/platform/drivers/msm_serial/bind
	rmmod hd2btprobe
	echo "chip off, stock driver back"
	;;
*)
	sed -n 2,5p "$0"; exit 1 ;;
esac
