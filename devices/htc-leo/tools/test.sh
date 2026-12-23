#!/bin/sh
# Test smdat and smdd on a PC against fakemodem (no phone, no root).
# Usage: ./test.sh        (needs gcc, python3)
set -u
here=$(cd "$(dirname "$0")" && pwd)
w=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$w"' EXIT
cd "$w"
for t in fakemodem smdat smdd; do
	gcc -O1 -Wall -Wextra -Werror -I"$here" -o $t "$here/$t.c" || exit 1
done
fail=0
ok()   { echo "  ok   $1"; }
bad()  { echo "  FAIL $1"; fail=1; }
modem() { ./fakemodem smem.bin --init >/dev/null; ./fakemodem smem.bin "$@" > fm.log 2>&1 & FM=$!; sleep 0.3; }
unmodem() { kill $FM 2>/dev/null; wait $FM 2>/dev/null; }
viol() { grep -q '^fakemodem down, 0 violation' fm.log; }

echo "1. three smdat runs in a row: open, attach, attach (the channel is never closed)"
modem --numeric
./smdat --fake smem.bin ATI > o1 2>&1; r1=$?
./smdat --fake smem.bin AT+CGMR > o2 2>&1; r2=$?
./smdat --fake smem.bin AT+CGMM > o3 2>&1; r3=$?
unmodem
[ $r1 = 0 ] && [ $r2 = 0 ] && [ $r3 = 0 ] && grep -q FAKE-MODEM o1 && grep -q 'FAKE-1.0' o2 && grep -q FAKE-MODEL o3 && \
	grep -q '^opened' o1 && grep -q '^attached' o2 && grep -q '^attached' o3 && grep -q '^detached' o3 \
	&& ok "opened once, attached twice, modem stayed OPENED" || bad "runs ($r1,$r2,$r3)"
grep -c 'modem -> ' fm.log | grep -qx 1 && ok "the modem changed state exactly once (OPENING -> OPENED)" || bad "modem state changes: $(grep 'modem ->' fm.log)"
viol && ok "modem saw no write to a field it owns" || bad "violations: $(grep VIOL fm.log)"

echo "2. refusals before touching anything"
modem
./smdat --fake smem.bin AT AT+CSQ >/dev/null 2>&1; [ $? = 2 ] && ok "two commands without --multi" || bad "multi"
./smdat --fake smem.bin ATD112 >/dev/null 2>&1; [ $? = 2 ] && ok "ATD never" || bad "ATD"
./smdat --fake smem.bin AT+CFUN=1 >/dev/null 2>&1; [ $? = 2 ] && ok "AT+CFUN=1 needs --unsafe" || bad "CFUN"
./smdat --fake smem.bin AT+CFUN=1 --unsafe >/dev/null 2>&1; [ $? = 2 ] && ok "flags after the command are commands, refused" || bad "order"
unmodem

echo "3. stale channel (modem left OPENED): refuse, write nothing"
modem --stale
./smdat --fake smem.bin AT > o 2>&1; r=$?
unmodem
[ $r = 1 ] && grep -q "nothing was written" o && ok "refused" || bad "stale rc=$r"
viol && ok "no violation" || bad "violation"

echo "4. modem never answers OPENED: apps put back to CLOSED"
modem --no-answer
./smdat --fake smem.bin AT > o 2>&1; r=$?
unmodem
[ $r = 1 ] && grep -q "after: apps=CLOSED" o && ok "clean give-up" || bad "no-answer rc=$r"

echo "5. --close: the real modem stays CLOSING; say so, refuse the next run without writing"
modem
./smdat --fake smem.bin --close AT > o 2>&1; r=$?
./smdat --fake smem.bin AT > o2 2>&1; r2=$?
unmodem
[ $r = 3 ] && [ $r2 = 1 ] && grep -q "nothing was written" o2 && viol && ok "warned, then refused, no write into CLOSING" || bad "close ($r,$r2) $(grep VIOL fm.log)"
modem --returns
./smdat --fake smem.bin --close AT > o 2>&1; r=$?
./smdat --fake smem.bin AT > o2 2>&1; r2=$?
unmodem
[ $r = 0 ] && [ $r2 = 0 ] && viol && ok "if the modem did come back, --close then reopen works" || bad "returns ($r,$r2)"

echo "5b. two programs at once: the second is refused"
modem
./smdat --fake smem.bin --listen 2 > o 2>&1 & P=$!
sleep 0.5
./smdat --fake smem.bin AT > o2 2>&1; r2=$?
wait $P
unmodem
[ $r2 = 1 ] && grep -q "another smdat/smdd" o2 && ok "lock" || bad "lock rc=$r2"

echo "6. modem crash (RESET) during the session"
modem --reset-after 300
./smdat --fake smem.bin --timeout 2 AT+CSQ > o 2>&1; r=$?
unmodem
[ $r = 0 ] && grep -q "not sent" o && viol && ok "no write after RESET, no violation" || bad "reset rc=$r $(grep VIOL fm.log)"

echo "7. smdd: bridge to a pty, policy, clean stop, restart"
modem --numeric
for round in 1 2; do
	./smdd --fake smem.bin --link "$w/ds" 2> dd.log & DD=$!
	sleep 0.6
	python3 -I "$here/ptyclient.py" "$w/ds" AT ATI 'AT+CFUN=1' ATD123 'AT+CPIN?' > cl.out 2>&1
	kill -TERM $DD; wait $DD; rd=$?
	grep -q 'FAKE-MODEM' cl.out && grep -q "'AT+CFUN=1' -> .*ERROR" cl.out && grep -q "CME ERROR: 10" cl.out && [ $rd = 0 ] \
		&& ok "round $round: answers, refusals, clean stop (rc 0)" || { bad "smdd round $round rc=$rd"; cat cl.out dd.log; }
	grep -q 'detached' dd.log || bad "smdd did not detach"
	[ $round = 1 ] && { grep -q 'opened' dd.log || bad "round 1 should open"; }
	[ $round = 2 ] && { grep -q 'attached' dd.log || bad "round 2 should attach"; }
done
unmodem
viol && ok "no violation over both rounds" || bad "violations: $(grep VIOL fm.log)"

echo "8. smdd: modem crash while open -> smdd leaves the channel alone and exits 3 without writing"
modem --reset-after 700
./smdd --fake smem.bin --link "$w/ds" 2> dd.log & DD=$!
wait $DD; rd=$?
unmodem
[ $rd = 3 ] && viol && ok "exit 3, no violation" || bad "smdd reset rc=$rd $(grep VIOL fm.log)"

[ $fail = 0 ] && echo "ALL OK" || { echo "SOME FAILED"; exit 1; }
