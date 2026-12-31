#!/bin/sh
# Test dalprobe on a PC against fakedsp (no phone, no root). It checks the probe against
# its own idea of the DAL protocol only, not against the real DSP.
# Usage: ./daltest.sh        (needs gcc)
set -u
here=$(cd "$(dirname "$0")" && pwd)
w=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$w"' EXIT
cd "$w"
for t in fakedsp dalprobe; do
	gcc -O1 -Wall -Wextra -Werror -I"$here" -o $t "$here/$t.c" || exit 1
done
fail=0
ok()  { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail=1; }
dsp() { ./fakedsp smem.bin --init >/dev/null; ./fakedsp smem.bin "$@" > fd.log 2>&1 & FD=$!; sleep 0.3; }
undsp() { kill $FD 2>/dev/null; wait $FD 2>/dev/null; }

echo "1. list (read only)"
dsp
./dalprobe --fake smem.bin > o.txt 2>&1
grep -q 'DAL_AQ_AUD .* dsp ' o.txt && grep -q 'DAL00 .* modem' o.txt && ok "channels listed with their type" || bad "list"
undsp

echo "2. open and listen, nothing sent"
dsp
./dalprobe --fake smem.bin -d audio -o -l 1 > o.txt 2>&1
grep -q 'channel opened' o.txt && ! grep -q SEND o.txt && ok "opened, no SEND" || bad "open"
undsp

echo "3. attach, info, detach"
dsp
./dalprobe --fake smem.bin -d audio -a > o.txt 2>&1
grep -q "service name 'DAL_AQ_AUD'" o.txt && grep -q "INFO reply: status=0" o.txt && grep -c 'SEND' o.txt | grep -q '^3$' && ok "3 messages sent, attach and info answered" || { bad "attach"; cat o.txt; }
undsp
grep -q 'down, 0 unexpected' fd.log && ok "the fake DSP saw only ATTACH, INFO, DETACH" || bad "fake DSP saw something else"

echo "4. attach to a second run (channel left OPENED by the first)"
dsp
./dalprobe --fake smem.bin -d audio -a --no-detach > o1.txt 2>&1
./dalprobe --fake smem.bin -d audio -a --no-detach > o2.txt 2>&1
grep -q 'channel attached' o2.txt && ok "second run attaches" || { bad "second run"; cat o2.txt; }
undsp

echo "5. silent DSP: one attach, then stop"
dsp --quiet
./dalprobe --fake smem.bin -d audio -a > o.txt 2>&1
[ "$(grep -c SEND o.txt)" = 1 ] && grep -q 'no reply' o.txt && ok "no retry, no further message" || { bad "silent"; cat o.txt; }
undsp

echo "6. dry run writes nothing"
dsp
cp smem.bin before.bin
./dalprobe --fake smem.bin -d audio -a --dry-run > o.txt 2>&1
cmp -s smem.bin before.bin && ok "SMEM unchanged" || bad "dry run wrote"
undsp
exit $fail
