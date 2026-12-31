#!/bin/sh
# Adds INT_MDP (19) to the VIC "irq-mapping" of an HD2 device tree blob, the
# same change as kernel patch 0082, so the vsync interrupt can be tested
# without building a new kernel. Works on a COPY: the input is never touched.
#
#   htc-leo-dtb-add-mdp-irq.sh IN.dtb OUT.dtb
#
# Then copy OUT.dtb to the ESP by hand (that is the user's step, with the card
# in the PC): keep the original dtb next to it, or point a second boot entry
# at the new one. Needs dtc and python3 on the PC.
set -eu
[ $# -eq 2 ] || { echo "usage: $0 IN.dtb OUT.dtb" >&2; exit 2; }
IN=$1; OUT=$2
[ "$IN" != "$OUT" ] || { echo "IN and OUT must differ" >&2; exit 2; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
dtc -I dtb -O dts -o "$T/in.dts" "$IN" 2>/dev/null
python3 -I - "$T/in.dts" "$T/out.dts" <<'PY'
import re, sys
src = open(sys.argv[1]).read()
m = re.search(r'(irq-mapping = <)([^>]*)(>;)', src)
if not m:
    sys.exit("no irq-mapping property found: not an HD2 / QSD8250 blob?")
cells = m.group(2).split()
pairs = list(zip(cells[0::2], cells[1::2]))
if len(cells) % 2:
    sys.exit("odd number of cells in irq-mapping")
if any(int(a, 16) == 19 for a, _ in pairs):
    sys.exit("INT_MDP (19) is already in irq-mapping: nothing to do")
new = m.group(1) + m.group(2).rstrip() + " 0x13 0xff" + m.group(3)
open(sys.argv[2], "w").write(src[:m.start()] + new + src[m.end():])
print("added: 0x13 0xff (INT_MDP, SMSM_FAKE_IRQ); %d entries before" % len(pairs))
PY
dtc -I dts -O dtb -o "$OUT" "$T/out.dts" 2>/dev/null
echo "wrote $OUT ($(wc -c < "$OUT") bytes, input $(wc -c < "$IN") bytes)"
