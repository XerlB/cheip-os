#!/bin/sh
# Add (or remove) a ONE-BOOT systemd-boot entry that starts the HD2 with the
# Bluetooth test device tree. Run on the PC with the card's first partition (the
# one mounted as /boot on the phone) mounted, as root:
#
#   sudo sh bt-boot-entry.sh /mnt/esp on  [bt|btuart]    create the entry
#   sudo sh bt-boot-entry.sh /mnt/esp off                remove it
#   sudo sh bt-boot-entry.sh /mnt/esp show               print what is there
#
# How it works: the new entry is a copy of loader/entries/pmos.conf with
# "devicetree dtbs/qcom-qsd8250-htc-leo-bt.dtb" and a file name that carries a
# boot counter ("pmos-bt+1.conf" = one try left). systemd-boot 263 (the one on
# the card) boots it first (its sort-key sorts before the normal entry), renames
# it "pmos-bt+0-1.conf" and, on the next boot, treats it as bad and boots the
# normal entry again. So after one test boot the phone is back to the normal
# device tree by itself, even after a battery pull. pmos.conf is never touched.
# The DTB files must already be in dtbs/ (the kernel package puts them there).
set -e
ESP=${1:?usage: $0 <mounted-esp> on|off|show [bt|btuart]}
CMD=${2:-show}
VAR=${3:-bt}
E=$ESP/loader/entries
[ -f "$E/pmos.conf" ] || { echo "no $E/pmos.conf: is $ESP the boot partition?" >&2; exit 1; }
case $CMD in
on)
	DTB=$ESP/dtbs/qcom-qsd8250-htc-leo-$VAR.dtb
	[ -f "$DTB" ] || { echo "missing $DTB (old image?)" >&2; exit 1; }
	rm -f "$E"/pmos-bt*.conf
	sed -e 's/^title .*/title postmarketOS (Bluetooth test, one boot)/' \
	    -e 's/^sort-key .*/sort-key 0-bluetooth-test/' \
	    -e "s|^devicetree .*|devicetree dtbs/qcom-qsd8250-htc-leo-$VAR.dtb|" \
	    "$E/pmos.conf" > "$E/pmos-bt+1.conf"
	grep -q '^sort-key' "$E/pmos-bt+1.conf" || sed -i '1a sort-key 0-bluetooth-test' "$E/pmos-bt+1.conf"
	echo "created $E/pmos-bt+1.conf:"; cat "$E/pmos-bt+1.conf"
	;;
off)
	rm -f "$E"/pmos-bt*.conf; echo "removed"
	;;
show)
	ls -l "$E"; for f in "$E"/*.conf; do echo "== $f"; cat "$f"; done
	;;
*)
	echo "usage: $0 <mounted-esp> on|off|show [bt|btuart]" >&2; exit 1 ;;
esac
