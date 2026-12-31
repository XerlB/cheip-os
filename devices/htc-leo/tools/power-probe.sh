#!/bin/sh
# HTC HD2: READ-ONLY look at everything about sleep, wake-up and the clock.
# Writes nothing, loads nothing, touches no hardware register (smemdump, if
# present, only reads the shared memory). Safe to run any time, as root or not
# (some lines are empty without root). Output goes to the screen: copy it to
# devices/htc-leo/POWER.md "measured" when it is worth keeping.
#
#   sh power-probe.sh
say() { printf '\n== %s ==\n' "$*"; }
cat_all() { for f in "$@"; do [ -r "$f" ] && printf '%s: %s\n' "$f" "$(cat "$f" 2>/dev/null | tr '\n' ' ')"; done; }

say "kernel and clock"
uname -r
date; date +%s
cat_all /sys/devices/system/clocksource/clocksource0/current_clocksource \
	/sys/devices/system/clocksource/clocksource0/available_clocksource
if [ -n "$(ls /sys/class/rtc 2>/dev/null)" ]; then
	ls /sys/class/rtc | sed 's/^/rtc: /'
else
	echo "rtc: none (the clock starts in 1970 at every boot)"
fi
for f in /var/lib/cheip/last-time /var/lib/cheip/manual-time; do
	[ -e "$f" ] && printf '%s: %s (file time %s)\n' "$f" "$(cat "$f")" "$(stat -c %y "$f")"
done
for s in htc-leo-clock cheip-shell chronyd; do
	[ -e /etc/init.d/$s ] && printf 'service %s: %s\n' "$s" "$(rc-service $s status 2>&1 | head -n 1)"
done
dmesg 2>/dev/null | grep -i -E "rtc|hctosys|setting system clock" | head -n 5

say "sleep states the kernel offers"
cat_all /sys/power/state /sys/power/mem_sleep /sys/power/pm_test /sys/power/wakeup_count \
	/sys/power/pm_wakeup_irq /sys/power/suspend_stats/success /sys/power/suspend_stats/fail \
	/sys/power/suspend_stats/last_failed_step /sys/power/suspend_stats/last_failed_dev

say "cpuidle (does the CPU rest?)"
cat_all /sys/devices/system/cpu/cpuidle/current_driver /sys/devices/system/cpu/cpuidle/current_governor
for d in /sys/devices/system/cpu/cpu0/cpuidle/state*; do
	[ -d "$d" ] || continue
	printf '%s: name=%s usage=%s time_us=%s' "$d" "$(cat $d/name 2>/dev/null)" "$(cat $d/usage 2>/dev/null)" "$(cat $d/time 2>/dev/null)"
	[ -r "$d/s2idle/usage" ] && printf ' s2idle_usage=%s s2idle_time_us=%s' "$(cat $d/s2idle/usage)" "$(cat $d/s2idle/time)"
	echo
done
cat_all /sys/module/cpuidle_qsd8250/parameters/clk_sleep_mask
awk '{print "uptime " $1 " s, idle " $2 " s (all cores)"}' /proc/uptime

say "wake-up sources"
for w in /sys/class/wakeup/wakeup*; do
	[ -d "$w" ] || continue
	printf '%s: name=%s active_count=%s event_count=%s wakeup_count=%s\n' "$(basename $w)" \
		"$(cat $w/name 2>/dev/null)" "$(cat $w/active_count 2>/dev/null)" \
		"$(cat $w/event_count 2>/dev/null)" "$(cat $w/wakeup_count 2>/dev/null)"
done | head -n 40
for f in /sys/bus/platform/drivers/htcleo-wakealarm/*/counter; do
	[ -e "$f" ] && echo "wake alarm driver: $(dirname $f)  counter=$(cat $f) hz=$(cat $(dirname $f)/hz) fired=$(cat $(dirname $f)/fired)"
done
for f in /sys/class/input/input*/name; do
	d=$(dirname $f)
	[ -e $d/device/power/wakeup ] || [ -e $d/power/wakeup ] || continue
	printf 'input %s: wakeup=%s\n' "$(cat $f)" "$(cat $d/device/power/wakeup 2>/dev/null || cat $d/power/wakeup 2>/dev/null)"
done

say "interrupts (top, counts since boot)"
sort -k2 -n -r /proc/interrupts 2>/dev/null | head -n 12

say "battery and charger"
for p in /sys/class/power_supply/*; do
	[ -d "$p" ] || continue
	printf '%s:' "$(basename $p)"
	for k in type status online present voltage_now current_now capacity charge_counter; do
		[ -r "$p/$k" ] && printf ' %s=%s' "$k" "$(cat $p/$k 2>/dev/null)"
	done
	echo
done

say "modem handshake words (read only)"
if command -v smemdump >/dev/null 2>&1; then
	smemdump 2>&1 | sed -n '/SMSM state words/,/channel table/p'
else
	echo "smemdump not installed (devices/htc-leo/tools/smemdump.c)"
fi
