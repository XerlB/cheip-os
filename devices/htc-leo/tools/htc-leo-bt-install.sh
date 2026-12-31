#!/bin/bash
# HTC HD2 (htc-leo): put the Bluetooth firmware ("patch RAM") on the phone.
# Run it on the PC.
#
# The Bluetooth half of the BCM4329B1 chip answers on its own, but its radio
# stays silent (a scan finds nothing) until the kernel loads a small firmware
# patch into the chip. The kernel looks for
#   /lib/firmware/brcm/BCM4329B1.htc,leo.hcd, then BCM4329B1.hcd
# That file is a vendor file and is NOT in this repository. This script puts
# it on the phone:
#
#   - from a file you give (--file FILE; best is the HTC one from your own
#     Android: adb pull /system/etc/firmware/BCM4329B1.hcd), or
#   - from a public GPL-era copy of the generic Broadcom BCM4329 patch (the
#     NextOS repository on GitHub, pinned to one commit and one SHA-256).
#     It is NOT the HTC build (17332 bytes against 17684), but the chip
#     accepted it on the phone (28 Dec 2026): "BCM4329B1 ... Patch",
#     "Generic FMRX 37.4 MHz", and a scan found devices.
#
# Before sending anything the script checks, on the PC, that the file is a
# well formed patch RAM file: a chain of HCI "write RAM" commands (0xfc4c)
# ending with one "launch RAM" (0xfc4e), nothing else, no byte left over.
#
# What it writes: ONE file, /lib/firmware/brcm/BCM4329B1.hcd. Two ways to
# reach the phone:
#
#   - over USB with ssh + sudo: only the DEVEL image has a login (user cheip,
#     known throwaway password "cheip", see README.md). The RELEASE image has
#     no remote login at all. No reboot; with --cycle it also powers the
#     Bluetooth chip off for 15 s and on again, which makes the kernel load the
#     file now.
#   - --root DIR: with the microSD card in the PC, DIR is the card's second
#     partition (the root file system, label pmOS_root) mounted on the PC. This
#     is the way for a release image. Needs sudo on the PC to write into the
#     mounted card; the phone loads the file at its next start.
#
# Roll back: delete that file (and --cycle again, or restart).
#
# Needs the device tree with Bluetooth (patch 0062, in the default device
# tree from image 10 on; before that, boot the "-bt" entry, see
# BLUETOOTH-GPS-CAMERA.md).
#
# Examples:
#   htc-leo-bt-install.sh --root /mnt/hd2root               # card in the PC
#   htc-leo-bt-install.sh --check                           # devel image over USB
#   htc-leo-bt-install.sh --iface enp0s20f0u4i2 --dry-run
#   htc-leo-bt-install.sh --iface enp0s20f0u4i2 --cycle
#   htc-leo-bt-install.sh --iface enp0s20f0u4i2 --file ~/BCM4329B1.hcd --cycle
set -eu
set -o pipefail

HOST=172.16.42.1
USER_NAME=cheip
# sudo password on the phone: only the devel image has one (known, throwaway)
SUDO_PASS=${HD2_SUDO_PASS:-cheip}
ROOT=
IFACE=
FILE=
NAME=BCM4329B1.hcd
DRY=0
CHECK=0
CYCLE=0
FORCE=0
# NextOS (public repository), one commit, and the SHA-256 of the file.
PUB_URL=https://raw.githubusercontent.com/wang80919/NextOS/67ed1777b08cd910f0b4c3e7dfce9859de44f459/projects/NextOS/devices/Amlogic-no/filesystem/usr/lib/kernel-overlays/base/lib/firmware/brcm/bcm4329.hcd
PUB_SHA256=7fbab01012c909b9b2de0fda3a76c43fa1c5c150e08642d7d1dbaf4d5ebf887c

usage() {
	sed -n '2,/^set -eu/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	cat <<'U'

Options:
  --check          read only: show what the phone has (model, kernel, files, Bluetooth log)
  --dry-run        check the file on the PC and show what would be written, write nothing
  --iface IF       use this network interface to reach the phone (needed when another
                   phone with the same address 172.16.42.1 may be plugged in)
  --host IP        phone address (default 172.16.42.1)
  --root DIR       card in the PC: DIR is its root partition, mounted. No ssh.
  --file FILE      use your own .hcd file instead of the public one
  --name NAME      file name in /lib/firmware/brcm (default BCM4329B1.hcd; the kernel tries
                   BCM4329B1.htc,leo.hcd first)
  --cycle          after installing, power the chip off 15 s and on again (loads the file now)
  --force          continue even if the SHA-256 of the public file differs
Set SSH_OPTS to add ssh options (example: SSH_OPTS="-o PreferredAuthentications=password").
Set HD2_SUDO_PASS if the sudo password of your devel image is not the default one.
U
}

while [ $# -gt 0 ]; do
	case "$1" in
	--check) CHECK=1 ;;
	--dry-run) DRY=1 ;;
	--iface) IFACE=$2; shift ;;
	--host) HOST=$2; shift ;;
	--root) ROOT=$2; shift ;;
	--file) FILE=$2; shift ;;
	--name) NAME=$2; shift ;;
	--cycle) CYCLE=1 ;;
	--force) FORCE=1 ;;
	-h|--help) usage; exit 0 ;;
	*) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
	esac
	shift
done

case "$SUDO_PASS" in
	*[!A-Za-z0-9._-]*|"") echo "HD2_SUDO_PASS: letters, digits and . _ - only" >&2; exit 2 ;;
esac
if [ -n "$ROOT" ]; then
	[ -d "$ROOT" ] || { echo "--root: no such directory: $ROOT" >&2; exit 2; }
	[ "$CYCLE" = 0 ] || { echo "--cycle needs the running phone (not with --root)" >&2; exit 2; }
	# the root partition of an HD2 Cheip OS image has our Bluetooth service
	[ -e "$ROOT/etc/init.d/htc-leo-bt-patch" ] || {
		echo "--root: $ROOT does not look like the root partition of the HD2 image" >&2
		echo "(no /etc/init.d/htc-leo-bt-patch). Nothing was changed." >&2; exit 2; }
fi

# only plain file names, nothing that could walk out of /lib/firmware/brcm
case "$NAME" in
	*[!A-Za-z0-9._,+-]*|""|.*) echo "bad --name" >&2; exit 2 ;;
esac

SSH_BASE=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=8)
[ -n "$IFACE" ] && SSH_BASE+=(-o "BindInterface=$IFACE")
# shellcheck disable=SC2206
[ -n "${SSH_OPTS:-}" ] && SSH_BASE+=($SSH_OPTS)
rsh() { ssh "${SSH_BASE[@]}" "$USER_NAME@$HOST" "$@"; }

say() { printf '%s\n' "$*"; }

# ---------------------------------------------------------------- the phone
if [ -z "$ROOT" ]; then
say "== route to $HOST (a second phone with the same address would show here)"
ip route get "$HOST" 2>&1 | head -2 || true
[ -z "$IFACE" ] && say "(no --iface given: if two phones are plugged in, give the interface of the HD2)"

MODEL=$(rsh 'tr -d "\0" < /proc/device-tree/model; echo; uname -r' 2>/dev/null) || {
	say "cannot reach the phone with ssh (cable? a release image has no ssh: use --root with the card in the PC)"; exit 1; }
DT_MODEL=$(printf '%s\n' "$MODEL" | sed -n 1p)
KERNEL=$(printf '%s\n' "$MODEL" | sed -n 2p)
say "== phone says: model='$DT_MODEL' kernel='$KERNEL'"
if [ "$DT_MODEL" != "HTC HD2" ]; then
	say "This is not the HD2 (model should be 'HTC HD2'). Nothing was changed."
	exit 1
fi

if [ "$CHECK" = 1 ]; then
	say "== Bluetooth firmware files on the phone"
	rsh 'ls -l /lib/firmware/brcm/ 2>/dev/null | grep -E "BCM4329|htc,leo" || echo "(none: the radio stays silent)"'
	say "== Bluetooth device and kernel log"
	rsh 'ls /sys/class/bluetooth 2>/dev/null || echo "(no hci device: device tree without Bluetooth?)"; dmesg 2>/dev/null | grep -i -E "Bluetooth: hci|hci_uart" | tail -15'
	exit 0
fi
elif [ "$CHECK" = 1 ]; then
	say "== Bluetooth firmware files on the card ($ROOT)"
	ls -l "$ROOT/lib/firmware/brcm/" 2>/dev/null | grep -E "BCM4329|htc,leo" || say "(none: the radio stays silent)"
	exit 0
fi

# ---------------------------------------------------------------- the file
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
OUT=$WORK/patch.hcd

if [ -n "$FILE" ]; then
	[ -s "$FILE" ] || { echo "no such file: $FILE" >&2; exit 2; }
	cp "$FILE" "$OUT"
else
	say "== downloading the public copy (NextOS, pinned commit)"
	curl -fsSL --max-time 60 -o "$OUT" "$PUB_URL"
	GOT=$(sha256sum "$OUT" | cut -d' ' -f1)
	if [ "$GOT" != "$PUB_SHA256" ]; then
		say "SHA-256 of the file is $GOT, expected $PUB_SHA256"
		[ "$FORCE" = 1 ] || { say "stopping (use --force if you know why it differs)"; exit 1; }
	fi
fi

# A patch RAM file is a chain of HCI command packets without the packet type
# byte: opcode (2 bytes, little endian), length (1 byte), data. Accept only
# "write RAM" 0xfc4c and a final "launch RAM" 0xfc4e, no byte left over.
python3 -I - "$OUT" <<'PY'
import sys
b = open(sys.argv[1], "rb").read()
if not (1000 <= len(b) <= 60000):
    sys.exit("patch RAM: size %d is not plausible" % len(b))
i = 0
n = 0
last = None
while i < len(b):
    if i + 3 > len(b):
        sys.exit("patch RAM: cut record at byte %d" % i)
    op = b[i] | (b[i + 1] << 8)
    ln = b[i + 2]
    if op not in (0xfc4c, 0xfc4e):
        sys.exit("patch RAM: unexpected command 0x%04x at byte %d (this is not a BCM patch RAM file)" % (op, i))
    if i + 3 + ln > len(b):
        sys.exit("patch RAM: record at byte %d runs past the end" % i)
    if last == 0xfc4e:
        sys.exit("patch RAM: data after the launch command")
    last = op
    i += 3 + ln
    n += 1
if last != 0xfc4e:
    sys.exit("patch RAM: no launch command at the end")
print("patch RAM looks right: %d bytes, %d records" % (len(b), n))
PY

SUM=$(sha256sum "$OUT" | cut -d' ' -f1)
say "== file to install: $(wc -c < "$OUT") bytes, sha256 $SUM"

if [ "$DRY" = 1 ]; then
	say "== dry run: nothing written. Would run on the phone (or in $ROOT with --root):"
	say "   sudo install -D -m 0644 -o root -g root /tmp/htc-leo-bt.hcd /lib/firmware/brcm/$NAME"
	[ "$CYCLE" = 1 ] && say "   then unbind / wait 15 s / bind the hci_uart_bcm serdev device"
	exit 0
fi

# ---------------------------------------------------------------- install
if [ -n "$ROOT" ]; then
	say "== writing $ROOT/lib/firmware/brcm/$NAME (sudo on this PC, if you are not root)"
	SU=; [ "$(id -u)" = 0 ] || SU=sudo
	$SU install -D -m 0644 -o root -g root "$OUT" "$ROOT/lib/firmware/brcm/$NAME"
	sync
	if [ "$(sha256sum "$ROOT/lib/firmware/brcm/$NAME" | cut -d' ' -f1)" != "$SUM" ]; then
		say "WARNING: the file on the card does not have the checksum expected ($SUM)"; exit 1
	fi
	say "== installed on the card, checksum matches. Unmount the card (sync first), put it in the phone and start it."
	say "   The phone loads the file by itself at start (service htc-leo-bt-patch, about 40 s after power on)."
	exit 0
fi
say "== copying to the phone (/tmp first)"
rsh 'cat > /tmp/htc-leo-bt.hcd' < "$OUT"
say "== installing /lib/firmware/brcm/$NAME (devel image: sudo password from HD2_SUDO_PASS, default cheip)"
# $NAME was checked above: letters, digits and . _ , + - only, so no quoting is needed
rsh "printf '%s\\n' '$SUDO_PASS' | sudo -S -p '' sh -c 'install -D -m 0644 -o root -g root /tmp/htc-leo-bt.hcd /lib/firmware/brcm/$NAME && sha256sum /lib/firmware/brcm/$NAME; rm -f /tmp/htc-leo-bt.hcd'" > "$WORK/remote.sum"
if ! grep -q "^$SUM " "$WORK/remote.sum"; then
	say "WARNING: the file on the phone does not have the checksum expected ($SUM)"
	exit 1
fi
say "== installed, checksum matches."

if [ "$CYCLE" = 1 ]; then
	say "== powering the Bluetooth chip off for 15 s and on again"
	rsh "printf '%s\\n' '$SUDO_PASS' | sudo -S -p '' sh -c '
		D=/sys/bus/serial/drivers/hci_uart_bcm
		S=\$(ls /sys/bus/serial/devices 2>/dev/null | grep -e - | head -n 1)
		[ -n \"\$S\" ] || { echo \"no serdev device: device tree without Bluetooth?\"; exit 1; }
		echo \"\$S\" > \$D/unbind
		sleep 15
		echo \"\$S\" > \$D/bind
		sleep 8
		dmesg | grep -i -E \"Bluetooth: hci0\" | tail -n 6'"
fi

cat <<N

Done. Check: on the phone, bluetoothctl power on; bluetoothctl scan on
(a Bluetooth device nearby must be visible). The kernel log should say
"BCM4329B1 ... Patch" and "Generic FMRX 37.4 MHz". Without --cycle, restart
the phone (or run this script again with --cycle) so the chip loads the file.
The chip keeps no address of its own after the patch (a made-up one): see
BLUETOOTH-GPS-CAMERA.md.
N
