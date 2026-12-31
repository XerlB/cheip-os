#!/bin/bash
# HTC HD2 (htc-leo): put the Wi-Fi nvram on the phone. Run it on the PC.
#
# The Wi-Fi chip (Broadcom BCM4329) cannot start without a small text file of
# board settings (the "nvram"). Without it the kernel says
#   brcmfmac: Direct firmware load for brcm/brcmfmac4329-sdio.txt failed
#   brcmfmac: brcmf_sdio_htclk: HT Avail timeout
# and there is no wlan0. The file is NOT in this repository (the project
# keeps every vendor file out of git). This script puts it on the phone:
#
#   - from a file you give (--nvram FILE, for example your own backup), or
#   - from the HD2 community kernel (public source code, GPL), which has
#     the settings of this board in a C string (--from-leo-kernel, default).
#     The text is cut out of the C file and checked line by line on your PC;
#     it is never stored in this repository.
#
# IMPORTANT (found on the phone, 23 Dec 2026): without a "macaddr=" line the
# firmware boots, then stops ("Failed to init wireless side, err: 21" in its
# console) and the driver says "enable F2: err=-62". The community text has no
# MAC, so this script adds one (see --mac).
#
# What it writes: ONE text file, /lib/firmware/brcm/brcmfmac4329-sdio.txt
# (nothing else, no reboot). Two ways to reach the phone:
#
#   - over USB with ssh + sudo: only the DEVEL image has a login (user cheip,
#     known throwaway password "cheip", see README.md). The RELEASE image has
#     no remote login at all.
#   - --root DIR: with the microSD card in the PC, DIR is the card's second
#     partition (the root file system, label pmOS_root) mounted on the PC. This
#     is the way for a release image. No phone, no ssh; needs sudo on the PC to
#     write into the mounted card.
#
# Roll back: delete that file (see WIFI.md).
#
# Examples:
#   htc-leo-wifi-install.sh --check                     # phone on USB, read only
#   htc-leo-wifi-install.sh --iface enp0s20f0u4i2 --dry-run
#   htc-leo-wifi-install.sh --iface enp0s20f0u4i2       # devel image over USB
#   htc-leo-wifi-install.sh --root /mnt/hd2root          # card in the PC
set -eu
set -o pipefail

HOST=172.16.42.1
USER_NAME=cheip
# sudo password on the phone: only the devel image has one (known, throwaway)
SUDO_PASS=${HD2_SUDO_PASS:-cheip}
ROOT=
IFACE=
SRC_MODE=leo
NVRAM_FILE=
MAC=auto
COUNTRY=
NAME=brcmfmac4329-sdio.txt
DRY=0
CHECK=0
FORCE=0
# The HD2 community kernel (marc1706/android_kernel_leo_3.0.16), pinned to one
# commit, and the SHA-256 of the text this script cuts out of it. If the
# download ever gives something else, the script stops.
LEO_URL=https://raw.githubusercontent.com/marc1706/android_kernel_leo_3.0.16/d3c58c6606637e4e21a48172fe06865d90d39fbc/arch/arm/mach-msm/board-htcleo-wifi-nvs.c
LEO_SHA256=3c18244764cd756bd7245caffcfea4b092c01182e2e2ee68b1ef016fb7000dbd
LEO_FILE=

usage() {
	sed -n '2,/^set -eu/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	cat <<'U'

Options:
  --check              read only: show what the phone has (model, kernel, files, Wi-Fi log)
  --dry-run            do everything on the PC and show what would be written, write nothing
  --iface IF           use this network interface to reach the phone (needed when another
                       phone with the same address 172.16.42.1 may be plugged in)
  --host IP            phone address (default 172.16.42.1)
  --root DIR           card in the PC: DIR is its root partition, mounted. No ssh.
  --nvram FILE         use your own nvram text file instead of the community one
  --leo-source FILE    use a local copy of board-htcleo-wifi-nvs.c instead of downloading it
  --mac auto|keep|AA:BB:..|random
                       auto   : (default) the nvram MUST carry a "macaddr=" line, the chip has
                                no address of its own on this board and its firmware stops
                                with "Failed to init wireless side, err: 21" without one.
                                Re-use the macaddr of the file already on the phone, else
                                make a random locally administered one (printed)
                       keep   : add no MAC line (only for an --nvram file that has its own)
                       AA:..  : write this MAC (the one printed in your old Windows/Android)
                       random : make a new locally administered MAC and print it
  --name FILE          file name in /lib/firmware/brcm (default brcmfmac4329-sdio.txt;
                       brcmfmac4329-sdio.htc,leo.txt is tried first by the kernel if present)
  --country XX        after installing, also run "iw reg reload; iw reg set XX" now
                       (not kept after a reboot, see WIFI.md)
  --force              continue even if the SHA-256 of the community text differs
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
	--nvram) SRC_MODE=file; NVRAM_FILE=$2; shift ;;
	--from-leo-kernel) SRC_MODE=leo ;;
	--leo-source) LEO_FILE=$2; shift ;;
	--mac) MAC=$2; shift ;;
	--name) NAME=$2; shift ;;
	--country) COUNTRY=$2; shift ;;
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
	[ -z "$COUNTRY" ] || { echo "--country needs the running phone (not with --root)" >&2; exit 2; }
	# the root partition of an HD2 Cheip OS image has our Wi-Fi service
	[ -e "$ROOT/etc/init.d/htc-leo-wifi-reload" ] || {
		echo "--root: $ROOT does not look like the root partition of the HD2 image" >&2
		echo "(no /etc/init.d/htc-leo-wifi-reload). Nothing was changed." >&2; exit 2; }
fi

# only plain file names, nothing that could walk out of /lib/firmware/brcm
case "$NAME" in
	*[!A-Za-z0-9._,+-]*|""|.*) echo "bad --name" >&2; exit 2 ;;
esac
case "$COUNTRY" in
	""|[A-Z][A-Z]) ;;
	*) echo "--country wants two capital letters (FR, IT, US...)" >&2; exit 2 ;;
esac
case "$MAC" in
	auto|keep|random) ;;
	[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]) ;;
	*) echo "--mac wants auto, keep, random or AA:BB:CC:DD:EE:FF" >&2; exit 2 ;;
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
	say "== Wi-Fi files on the phone"
	rsh 'ls -l /lib/firmware/brcm/ 2>/dev/null | grep -E "4329|htc" ; echo "(nvram files are the .txt ones; .zst = compressed firmware)"'
	say "== Wi-Fi in the kernel log"
	rsh 'dmesg 2>/dev/null | grep -i -E "brcm|HT Avail|wlan|cfg80211" | tail -20'
	say "== network devices"
	rsh 'ls /sys/class/net; ls /sys/class/ieee80211 2>/dev/null; nmcli -t -f DEVICE,TYPE,STATE device 2>/dev/null; nmcli radio 2>/dev/null; iw reg get 2>/dev/null | head -3'
	exit 0
fi
elif [ "$CHECK" = 1 ]; then
	say "== Wi-Fi files on the card ($ROOT)"
	ls -l "$ROOT/lib/firmware/brcm/" 2>/dev/null | grep -E "4329|htc" || say "(none)"
	exit 0
fi

# ---------------------------------------------------------------- the text
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
OUT=$WORK/nvram.txt

if [ "$SRC_MODE" = file ]; then
	[ -s "$NVRAM_FILE" ] || { echo "no such file: $NVRAM_FILE" >&2; exit 2; }
	cp "$NVRAM_FILE" "$OUT"
else
	CFILE=$WORK/leo.c
	if [ -n "$LEO_FILE" ]; then
		cp "$LEO_FILE" "$CFILE"
	else
		say "== downloading the HD2 community kernel file (pinned commit)"
		curl -fsSL --max-time 60 -o "$CFILE" "$LEO_URL"
	fi
	# Cut the C string "hardcoded_nvs" out of the source: only the quoted
	# lines between "hardcoded_nvs =" and the first ";".
	python3 -I - "$CFILE" "$OUT" <<'PY'
import re, sys
src = open(sys.argv[1], errors="replace").read()
m = re.search(r'hardcoded_nvs\s*=\s*(.*?);', src, re.S)
if not m:
    sys.exit("hardcoded_nvs not found in the source file")
parts = re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))
text = "".join(parts).replace("\\n", "\n")
sys.stdout = open(sys.argv[2], "w")
sys.stdout.write(text)
PY
	GOT=$(sha256sum "$OUT" | cut -d' ' -f1)
	if [ "$GOT" != "$LEO_SHA256" ]; then
		say "SHA-256 of the text is $GOT, expected $LEO_SHA256"
		[ "$FORCE" = 1 ] || { say "stopping (use --force if you know why it differs)"; exit 1; }
	fi
fi

# Checks on the PC, line by line: nothing but "key=value" text, printable
# ASCII, no "#" (the driver reads "#" as a comment), small, no old MAC left.
python3 -I - "$OUT" <<'PY'
import re, sys
data = open(sys.argv[1], "rb").read()
if not data or len(data) > 4000:
    sys.exit("nvram: empty or too big (%d bytes)" % len(data))
try:
    text = data.decode("ascii")
except UnicodeDecodeError:
    sys.exit("nvram: not plain ASCII text")
keys = set()
for n, line in enumerate(text.split("\n"), 1):
    if not line.strip() or line.lstrip().startswith("#"):
        continue
    if not re.fullmatch(r"[A-Za-z0-9_.]+=[\x20-\x7e]*", line.rstrip("\r")):
        sys.exit("nvram: line %d is not key=value: %r" % (n, line[:40]))
    keys.add(line.split("=", 1)[0])
need = {"sromrev", "xtalfreq"}
if not need <= keys:
    sys.exit("nvram: missing %s (a BCM4329 board file has at least these)" % sorted(need - keys))
print("nvram text looks right: %d bytes, %d keys" % (len(data), len(keys)))
PY

# the MAC line
if [ "$MAC" = auto ]; then
	if [ -n "$ROOT" ]; then
		OLD=$(grep -h '^macaddr=' "$ROOT/lib/firmware/brcm/$NAME" 2>/dev/null | tail -n1 | cut -d= -f2 || true)
	else
		OLD=$(rsh "grep -h '^macaddr=' /lib/firmware/brcm/$NAME 2>/dev/null | tail -n1 | cut -d= -f2" 2>/dev/null || true)
	fi
	case "$OLD" in
	[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F]:[0-9a-fA-F][0-9a-fA-F])
		MAC=$OLD; say "== keeping the macaddr of the file already on the phone" ;;
	*)
		if grep -q '^macaddr=' "$OUT"; then MAC=keep; say "== the nvram text has its own macaddr"; else MAC=random; fi ;;
	esac
fi
case "$MAC" in
keep) ;;
random)
	# locally administered, unicast: first byte xxxxxx10
	MAC=$(python3 -I -c 'import os;b=bytearray(os.urandom(6));b[0]=(b[0]&0xfc)|2;print(":".join("%02x"%x for x in b))')
	say "== random MAC: $MAC (write it down if you want the same one next time: --mac $MAC)"
	;;
esac
if [ "$MAC" != keep ]; then
	sed -i '/^macaddr=/d' "$OUT"
	[ -n "$(tail -c1 "$OUT")" ] && echo >> "$OUT"
	echo "macaddr=$MAC" >> "$OUT"
fi

SUM=$(sha256sum "$OUT" | cut -d' ' -f1)
say "== file to install: $(wc -c < "$OUT") bytes, sha256 $SUM"
say "== key names (values not shown):"
cut -d= -f1 "$OUT" | tr '\n' ' '; echo

if [ "$DRY" = 1 ]; then
	say "== dry run: nothing written. Would run on the phone (or in $ROOT with --root):"
	say "   sudo install -D -m 0644 -o root -g root /tmp/htc-leo-nvram.txt /lib/firmware/brcm/$NAME"
	[ -n "$COUNTRY" ] && say "   sudo iw reg reload; sudo iw reg set $COUNTRY"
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
	exit 0
fi
say "== copying to the phone (/tmp first)"
rsh 'cat > /tmp/htc-leo-nvram.txt' < "$OUT"
say "== installing /lib/firmware/brcm/$NAME (devel image: sudo password from HD2_SUDO_PASS, default cheip)"
# $NAME was checked above: letters, digits and . _ , + - only, so no quoting is needed
rsh "printf '%s\\n' '$SUDO_PASS' | sudo -S -p '' sh -c 'install -D -m 0644 -o root -g root /tmp/htc-leo-nvram.txt /lib/firmware/brcm/$NAME && sha256sum /lib/firmware/brcm/$NAME; rm -f /tmp/htc-leo-nvram.txt'" | tee "$WORK/remote.sum"
if ! grep -q "^$SUM " "$WORK/remote.sum"; then
	say "WARNING: the file on the phone does not have the checksum expected ($SUM)"
	exit 1
fi
say "== installed, checksum matches."

if [ -n "$COUNTRY" ]; then
	say "== regulatory domain $COUNTRY (until the next reboot)"
	rsh "printf '%s\\n' '$SUDO_PASS' | sudo -S -p '' sh -c 'iw reg reload; iw reg set $COUNTRY; iw reg get | head -3'"
fi

cat <<N

Next: restart the phone (the driver only reads the file when it starts),
then run again with --check. Success: no "HT Avail timeout" in the log,
"wlan0" listed, and "nmcli device" shows wlan0.
N
