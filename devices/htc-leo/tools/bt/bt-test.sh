#!/bin/sh
# Bluetooth bring-up helper for the HTC HD2, run ON THE PHONE (busybox sh).
# Not installed by any package: copy it to /tmp and run it by hand.
# Background and test plan: devices/htc-leo/BLUETOOTH-GPS-CAMERA.md
#
#   bt-test.sh status        read only: what the kernel and BlueZ see
#   bt-test.sh fw <file>     copy the patch RAM file to /lib/firmware/brcm
#   bt-test.sh cycle [secs]  power the chip off (default 15 s), then on again,
#                            so the driver loads the patch RAM file
#   bt-test.sh scan [secs]   look for devices around (default 10 s)
#
# Nothing here touches NAND or the card; "fw" and "cycle" need root.

SD=/sys/bus/serial/devices
DRV=/sys/bus/serial/drivers/hci_uart_bcm

as_root() { [ "$(id -u)" = 0 ] && "$@" || { command -v doas >/dev/null && doas "$@" || sudo "$@"; }; }

serdev() {
	# the serdev device the HD2 device tree creates under UART1DM
	ls "$SD" 2>/dev/null | head -n 1
}

case "$1" in
status)
	echo "== serdev device: $(serdev)"
	echo "== driver bound:  $(ls "$DRV" 2>/dev/null | grep -v -e bind -e uevent -e module | tr '\n' ' ')"
	echo "== /sys/class/bluetooth: $(ls /sys/class/bluetooth 2>/dev/null | tr '\n' ' ')"
	echo "== rfkill:"; rfkill list 2>&1
	echo "== kernel messages (Bluetooth, BCM, hci, msm_serial):"
	dmesg 2>/dev/null | grep -i -E "bluetooth|bcm|hci|serial|uart" | tail -n 40
	echo "== firmware file:"; ls -l /lib/firmware/brcm/BCM4329B1.hcd* 2>&1
	echo "== BlueZ:"; (timeout 5 bluetoothctl show 2>&1 | head -n 12)
	;;
fw)
	[ -f "$2" ] || { echo "usage: $0 fw <BCM4329B1.hcd>"; exit 1; }
	as_root install -D -m 644 "$2" /lib/firmware/brcm/BCM4329B1.hcd && echo "installed"
	;;
cycle)
	S=$(serdev); T=${2:-15}
	[ -n "$S" ] || { echo "no serdev device: wrong device tree?"; exit 1; }
	echo "powering the chip off: unbind $S"
	echo "$S" | as_root tee "$DRV/unbind" >/dev/null || exit 1
	echo "waiting $T s (the chip only resets fully after a while without power)"
	sleep "$T"
	echo "powering on: bind $S"
	echo "$S" | as_root tee "$DRV/bind" >/dev/null || exit 1
	sleep 8
	dmesg | grep -i -E "bluetooth|bcm|hci" | tail -n 20
	;;
scan)
	T=${2:-10}
	as_root rc-service bluetooth start 2>&1 | tail -n 1
	timeout 8 bluetoothctl power on 2>&1 | tail -n 2
	timeout "$((T + 5))" bluetoothctl --timeout "$T" scan on 2>&1 | tail -n 30
	;;
*)
	sed -n 2,13p "$0"; exit 1 ;;
esac
