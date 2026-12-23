#!/bin/sh
# Test the protocol code of the htcleo-smd-tty kernel module on a PC, against
# fakemodem (no phone, no root, no kernel). The module's own file
# htcleo-smd-core.h is taken out of the kernel patch, so what is tested is
# what the patch ships.
# Usage: ./smdtty-test.sh [PATCH]    (needs gcc, awk; about 20 s)
set -u
here=$(cd "$(dirname "$0")" && pwd)
patch=${1:-$here/../kernel/pending/0091-tty-add-the-htcleo-smd-tty-modem-at-channel-driver.patch}
[ -f "$patch" ] || { echo "no patch $patch"; exit 2; }
w=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$w"' EXIT
cd "$w" || exit 1
# the new file's lines of the patch ("+..." after its "+++ b/drivers/tty/htcleo-smd-core.h" header)
awk '/^\+\+\+ b\/drivers\/tty\/htcleo-smd-core.h/{on=1;next} /^diff --git/{on=0} on && /^@@/{next} on && /^\+/{print substr($0,2)}' "$patch" > htcleo-smd-core.h
[ -s htcleo-smd-core.h ] || { echo "could not extract htcleo-smd-core.h from the patch"; exit 2; }
gcc -O1 -Wall -Wextra -Werror -I"$here" -o fakemodem "$here/fakemodem.c" || exit 1
gcc -O1 -Wall -Wextra -Werror -I. -o harness "$here/smdtty-harness.c" || exit 1
gcc -O1 -Wall -Wextra -Werror -I"$here" -o filter "$here/smdtty-filter.c" || exit 1
fail=0
ok()   { echo "  ok   $1"; }
bad()  { echo "  FAIL $1"; fail=1; }
modem() { ./fakemodem smem.bin --init >/dev/null; ./fakemodem smem.bin "$@" > fm.log 2>&1 & FM=$!; sleep 0.3; }
unmodem() { kill $FM 2>/dev/null; wait $FM 2>/dev/null; }
viol() { grep -q '^fakemodem down, 0 violation' fm.log; }

echo "1. open once, then attach (the module is loaded again), data both ways"
modem --numeric
./harness smem.bin connect > o1 2>&1; r1=$?
./harness smem.bin connect > o2 2>&1; r2=$?
./harness smem.bin send AT+CGMR > o3 2>&1
./harness smem.bin connect > o4 2>&1; r4=$?
unmodem
[ $r1 = 0 ] && grep -q '^opened' o1 && ok "first connect opens" || bad "first ($r1): $(cat o1)"
[ $r2 = 0 ] && grep -q '^attached' o2 && [ $r4 = 0 ] && grep -q '^attached' o4 && ok "later connects attach" || bad "attach ($r2,$r4)"
grep -q 'FAKE-1.0' o3 && ok "AT+CGMR answered (numeric result 0)" || bad "answer: $(cat o3)"
grep -c 'modem -> ' fm.log | grep -qx 1 && ok "the modem changed state once (OPENING -> OPENED), never closed" || bad "modem states: $(grep 'modem ->' fm.log)"
grep -c '^apps ' fm.log | grep -qx 2 && ok "apps wrote its state twice only (OPENING, OPENED)" || bad "apps writes: $(grep '^apps' fm.log)"
viol && ok "the modem saw no write to a field it owns" || bad "violations: $(grep VIOL fm.log)"

echo "2. data volume: 3000 commands through the 8 KiB rings (wrap around)"
modem --numeric
./harness smem.bin connect >/dev/null 2>&1
./harness smem.bin stress 3000 > o 2>&1; r=$?
unmodem
[ $r = 0 ] && ok "$(cat o)" || bad "stress: $(cat o)"
viol && ok "no violation" || bad "violations: $(grep VIOL fm.log)"

echo "3. stale channel (modem OPENED, apps CLOSED): refused, nothing written"
modem --stale
./harness smem.bin connect > o 2>&1; r=$?
unmodem
[ $r = 1 ] && grep -q 'not OPENING' o && ok "refused" || bad "stale rc=$r $(cat o)"
grep -c '^apps ' fm.log | grep -qx 0 && ok "apps wrote nothing" || bad "apps wrote: $(grep '^apps' fm.log)"

echo "4. somebody closes the channel behind our back, the modem goes CLOSING: we refuse, write nothing more"
modem --numeric
./harness smem.bin connect >/dev/null 2>&1
./harness smem.bin poke-closed >/dev/null 2>&1
sleep 0.2
./harness smem.bin connect > o 2>&1; r=$?
unmodem
[ $r = 1 ] && grep -q 'not OPENING' o && ok "refused in apps CLOSED / modem CLOSING" || bad "closing rc=$r $(cat o)"
grep -c '^apps ' fm.log | grep -qx 3 && ok "only the three writes of the setup and the rogue close" || bad "apps writes: $(grep '^apps' fm.log)"
viol && ok "no violation (in particular no OPENING into CLOSING)" || bad "violations: $(grep VIOL fm.log)"

echo "5. the modem never answers our OPENING: apps is left OPENING, never CLOSED"
modem --no-answer
./harness smem.bin connect 1000 600 > o 2>&1; r=$?
st=$(./harness smem.bin state)
unmodem
[ $r = 1 ] && echo "$st" | grep -q 'apps=OPENING' && ok "gave up, apps still OPENING" || bad "no-answer rc=$r $st"
grep -q 'apps 1 -> 0' fm.log && bad "apps wrote CLOSED" || ok "apps never wrote CLOSED"

echo "6. the modem answers late: the next connect finishes the handshake"
modem --slow 900 --numeric
./harness smem.bin late > o 2>&1; r=$?
unmodem
[ $r = 0 ] && grep -q 'first try gave up' o && grep -q '^opened' o && grep -q 'apps=OPENED modem=OPENED' o && ok "late answer handled" || bad "late rc=$r $(cat o)"
viol && ok "no violation" || bad "violations: $(grep VIOL fm.log)"

echo "7. modem crash while open: smdc_check reports it, and nothing is written afterwards"
modem --reset-after 400 --numeric
./harness smem.bin connect >/dev/null 2>&1
before=$(grep -c '^apps ' fm.log)
./harness smem.bin watch 3000 > o 2>&1; r=$?
sleep 0.2
unmodem
[ $r = 3 ] && grep -q 'lost after' o && ok "lost detected: $(grep 'lost after' o | cut -c1-60)" || bad "watch rc=$r $(cat o)"
[ "$(grep -c '^apps ' fm.log)" = "$before" ] && viol && ok "no write after the crash" || bad "writes after crash: $(grep '^apps' fm.log)"

echo "8. wild FIFO pointer in an OPENED/OPENED channel: refused"
./fakemodem smem.bin --init >/dev/null
./harness smem.bin bad-ptr >/dev/null 2>&1
./harness smem.bin connect > o 2>&1; r=$?
[ $r = 1 ] && grep -q 'FIFO pointers' o && ok "refused" || bad "bad-ptr rc=$r $(cat o)"

echo "9. smdtty-filter in front of a tty (a pty that answers 0 to every line plays the driver)"
cat > fakedev.py <<'PY'
import os, sys, select, time
m, s = os.openpty()
import termios, tty
tty.setraw(s)
open(sys.argv[1], "w").write(os.ttyname(s))
log = open(sys.argv[2], "w")
buf = b""
end = time.time() + 6
while time.time() < end:
    r, _, _ = select.select([m], [], [], 0.1)
    if r:
        buf += os.read(m, 256)
        while b"\r" in buf:
            line, buf = buf.split(b"\r", 1)
            log.write(line.decode() + "\n"); log.flush()
            os.write(m, b"0\r")
PY
python3 -I fakedev.py devname seen.log &
sleep 0.5
./filter --tty "$(cat devname)" --link "$w/ds" 2> fl.log & FLT=$!
sleep 0.5
python3 -I "$here/ptyclient.py" "$w/ds" AT AT+CGMR AT+CFUN=1 ATD112 'AT+HTCX' 'AT+CSQ' > cl.out 2>&1
kill -TERM $FLT; wait $FLT
grep -q "'AT' -> b'0" cl.out && grep -q "'AT+CGMR' -> b'0" cl.out && grep -q "'AT+CSQ' -> b'0" cl.out && ok "read-only queries pass" || { bad "queries"; cat cl.out; }
grep -q "'AT+CFUN=1' -> .*ERROR" cl.out && grep -q "'ATD112' -> .*ERROR" cl.out && grep -q "'AT+HTCX' -> .*ERROR" cl.out && ok "AT+CFUN=1, ATD, AT+HTC refused with ERROR" || { bad "refusals"; cat cl.out; }
sleep 1
[ "$(cat seen.log | tr '\n' ' ')" = "AT AT+CGMR AT+CSQ " ] && ok "the device saw only the three queries" || bad "device saw: $(cat seen.log | tr '\n' ' ')"

[ $fail = 0 ] && echo "ALL OK" || { echo "SOME FAILED"; exit 1; }
