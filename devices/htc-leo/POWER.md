# HTC HD2: sleep, wake-up and the clock (study, design, plan)

Status: **design and study only.** Nothing in this note was run on the phone
by the author of this branch (`agent/suspend2`, no phone access). Labels used
everywhere:

- **tested**: seen on the phone by the project (from the port notes: the
  `pm_test` ladder, the cpuidle counters, the freezes of 23 and 29 Dec).
- **source**: read in public source code (links in section 11), not run here.
- **deduced**: follows from the two above, not checked.
- **unknown**: nobody knows yet.

## 1. Short answers

1. **Is a safe suspend possible without the modem handshake?** Probably yes:
   suspend-to-idle (`echo freeze > /sys/power/state`) keeps the CPU in WFI with
   everything powered and never touches the shared memory with the modem
   (deduced). It saves the CPU time of the kernel ticks, of the shell and of
   the drivers, but not what only the modem can switch off (PLLs, crystal,
   memory self-refresh). How much that is on this phone is **unknown**:
   section 3 gives a way to measure it with the battery gauge.
2. **What the modem handshake needs**: write the "I want to sleep" bit in the
   apps power word (word 3), a sleep length and a wake-up interrupt mask in
   shared-memory item 334, ring the doorbell, wait for the modem to answer
   "RSA" in word 6, then switch off the core. About 15 steps (section 4). The
   danger is not the handshake itself but everything around it: the core wakes
   at physical address 0 with the MMU off, the timer stops, the modem decides
   alone when to wake the phone, and a mistake is a dead phone with no log.
   The same kind of deep sleep **hung and did not wake** on this phone in
   September (the older project, section 2).
3. **Wake-ups**: today only the power key (patch 0072). A timed wake-up needs
   the new alarm driver (pending patches 0076/0077). USB cable, modem ring and
   charger have **no wake path yet** (section 6). The shell asks the kernel to
   sleep through `cheip-helper sleep` and `/usr/libexec/cheip/cheip-sleep`;
   this branch writes that helper for the HD2 but does **not install it**.
4. **The clock**: there is no clock chip for Linux. Safest default, written
   and shell-checked on this branch: **a saved-time file restored very early
   (fake-hwclock style) plus the network time the shell already fetches**.
   Chrony is optional, not added (section 5). The modem does keep a real clock
   (the old Android kernels read it through an RPC call), but the first RPC
   call to the modem froze the phone, so that route is last in the plan.

## 2. What exists today

| Fact | Label | Where |
|---|---|---|
| No `rtc` node, no `/sys/class/rtc`: the clock starts in 1970 at every boot. The kernel config has `RTC_HCTOSYS=y` and `RTC_SYSTOHC=y`, so any RTC that appears later is read at boot with no other change | tested / source | `work/chk6/phone.config` |
| `CONFIG_SUSPEND`, `PM_SLEEP`, `CPU_IDLE`, `ARM_CPU_SUSPEND` on; `PM_DEBUG` and `PM_WAKELOCKS` off in that config (image 7 had `PM_DEBUG`) | source | same file |
| cpuidle driver 0070/0071: one state, WFI. Idle about 93 %, about 700 wakeups per second, SD card interrupt 27 the biggest | tested | image 6 notes |
| `pm_test` ladder: `freezer` ok, `devices` ok (an I2C bus error `0x43c8` twice and `mmc1 -110` at runtime resume, the system recovered). The levels `platform` and the real sleep were not tried | tested | image 7 notes |
| Power key is a wake-up source and the SD card keeps its power in suspend (0072); GPIO parent interrupts are `IRQF_NO_SUSPEND` and the GPIO irq chip has `IRQCHIP_SKIP_SET_WAKE`, so a wake-up GPIO stays live in suspend-to-idle | source + deduced | `pinctrl-qsd8250.c` lines 406 and 768 |
| `AT+CFUN?` (29 Dec) and one NULL RPC call to program `0x30000048` (29 Dec) were each followed by a frozen phone: ping answers, sshd does not. Patch 0090 (proc_comm timeout) was **in** the image both times, so the freeze is not only the proc_comm spin | tested | `TELEPHONY.md`, `AUDIO.md` |
| Older project (same phone, downstream 3.0 style kernel, `work/ref/akprof_status.md`, 5 Sept): "deep sleep" (`echo mem`) **on battery: the phone slept and never woke, battery pull needed**; on the cable it only slept the screen because a `vbus_present` wakelock held it. They then kept a wakelock and never used deep sleep again | tested (other kernel) | `akprof_status.md` around line 1705 |
| Same project: when the modem restarted without a network time, the clock "fell back to the RTC (31 Aug)", then the network time fixed it. So the modem has a real clock that survives | tested (other kernel) | `akprof_status.md` line 888 |
| In the working Android 4 (ICS) kernel log of this phone: `using rtc device, msm_rtc, for alarms` and `rs30000048:00010000 ... registered msm_rtc as rtc0` at 1.49 s | tested (other kernel) | `work/ref/akprof_dmesg-ics-working.txt` line 257 |
| The shell already keeps a "last known time" file (`/var/lib/cheip/last-time`), sets the date from it when it is behind, and runs `busybox ntpd -q` when there is a default route | source | `system/cheip-shell.initd` lines 105-122, `system/cheip-helper` `autotime` |

## 3. Suspend-to-idle against real power collapse

### What each one does

| | Suspend-to-idle (`freeze`) | Power collapse (Android style) |
|---|---|---|
| CPU | waits in WFI, powered, clock may be lowered | core and L2 powered off, restarts from a reset vector |
| Kernel tick, shell, services | stopped (processes frozen, tick off) | same |
| Devices | suspended by their drivers (clocks off through proc_comm) | same |
| Modem | not told anything; keeps its own power state | is told, decides the sleep depth, **owns the wake-up** |
| What the modem can then switch off | only what it can with Linux "running": probably little | PLLs, crystal (TCXO), memory self-refresh, "VDD minimisation" (deduced from the old code) |
| Wake sources | any interrupt kept live (power key today) | only the interrupts listed in a mask the modem watches |
| Time | the kernel clock stands still (see section 5) | the DG timer stops; the old kernels re-read a modem slow clock to catch up |
| New code needed | none for the sleep itself; a wake alarm for timed wake-ups | SMSM handshake, wake mask, reset vector, CPU state save and restore, timer resync |
| Danger | a driver that does not resume (SD card, I2C, USB) | dead phone, no log (see section 4) |

So suspend-to-idle gives the part of the saving that Linux controls on its own:
no ticks, no userspace, no driver polling (the charger polls every 2 s, the
smd driver every 200 ms; both on freezable work queues, so they stop), and
the clock gating the drivers already do on suspend. Power collapse adds what
only the modem can do. **The size of each part is unknown.** Old kernels on the
same SoC suggest the modem-controlled part is the big one, but no number for
this phone exists. Do not promise a battery life from this note.

Another reading of the old code worth keeping: the Code Aurora kernel for the
QSD8x50 writes `0x1b` to `APPS_CLK_SLEEP_EN` before WFI, other chips `0x1f`
(`pm.c`, function `msm_pm_enter_prep_hw`). Our cpuidle driver (0070) mentions
`0x1f` as the HTC value and refuses bits above `0x1f`. If `clk_sleep_mask` is
tried, **try 27 (`0x1b`) first**, 31 only after that.

### How to measure it by design

Tool: the DS2746 gauge. It has an accumulated-current register (ACR, registers
`0x10`/`0x11`; patch 0004 already names the address and does not expose it).
From the datasheet as remembered, **to be checked against the Maxim datasheet**:
one ACR step is 6.25 uVh; with the 20 mohm sense resistor of the device tree
that is 0.3125 mAh per step. The instantaneous `current_now` is only a
cross-check (patch 0004 says its own scale is "to be verified").

Rules for a fair measurement: battery only (a charger hides everything), screen
off with backlight 0, same Wi-Fi state in both runs, same start charge, every
run 10 minutes or more (at 10 mA, 10 minutes is 1.7 mAh, only about 5 steps),
read ACR before and after, never rely on the kernel clock (it stops in
suspend-to-idle) but on the alarm counter (section 8, step 6) or a stopwatch.

| Run | Setup | Tells |
|---|---|---|
| M0 | screen off, shell in standby, Wi-Fi up, plain WFI | today |
| M1 | like M0 with Wi-Fi unloaded and the shell stopped | floor of "awake" |
| M2 | suspend-to-idle for 10 minutes with the alarm | what Linux alone saves: compare to M1 |
| M3 | M1 with `clk_sleep_mask` 27 then 31 | the HTC trick, if it is safe |

Decision rule: if M2 is within a few percent of M1, suspend-to-idle gives only
CPU and userspace savings and the real gain would need power collapse; if M2
is far below M1, stay with suspend-to-idle for now and do not touch the modem.

### Why suspend-to-idle should not need the modem (deduced)

- It never writes the SMSM words or the shared memory: it is the same as the
  plain WFI that runs today, with the kernel's own devices put to sleep. The
  `pm_test` ladder already passed `devices` (section 2).
- Nobody in the kernel takes the modem interrupts (VIC 0 and 5, patch 0091
  polls instead), so a modem interrupt cannot wake or confuse the sleep.
- Remaining risks are all on the Linux side: the SD card (`-110` at runtime
  resume was seen; the root file system is on it), the I2C bus error seen at
  `devices` level, the USB gadget (the cable link drops during the sleep), Wi-Fi
  and Bluetooth (no resume handling is known, they may need a reload as at
  boot). Run the first real sleep from a script in `/run` (RAM) after `sync`.

## 4. The modem handshake

Source: Code Aurora `android-msm-2.6.35`, `arch/arm/mach-msm/pm.c`
(`msm_sleep()`), `irq.c`, `smd.c`, `smd_private.h`, `idle-v7.S`. That tree has
`pm.c` and not `pm2.c`. Its Scorpion branch (`CONFIG_ARCH_MSM_SCORPION`) is the
one that matches the QSD8250 (power-master words, "DEM").

### Words and items (names from the source, offsets checked against the layout this branch already uses)

| What | Where | Who writes |
|---|---|---|
| Apps state word | SMSM word 0 | Linux (`INIT SMDINIT RPCINIT RUN` at boot in the old kernels: `smd_core_init()`) |
| Modem state word | SMSM word 1 | modem |
| Apps "power slave" word | SMSM word 3 (`SMSM_STATE_APPS_DEM`), bits `DEM_SLAVE_*`: `RUN 0x1`, `PWRC 0x2`, `PWRC_EARLY_EXIT 0x8`, `WFPI 0x10`, `SLEEP 0x20`, `SLEEP_EXIT 0x40`, `PWRC_SUSPEND 0x200` | Linux |
| "Power master" word | SMSM word 6 (`SMSM_STATE_POWER_MASTER_DEM`), low 6 bits are the apps part: `RUN 0x1`, `RSA 0x2` (ready to sleep, the modem's yes), `PWRC_EARLY_EXIT 0x4`, `SLEEP_EXIT 0x8`, `READY 0x10`, `SLEEP 0x20` | modem |
| Sleep data | SMEM item 334 `APPS_DEM_SLAVE_DATA`, 56 bytes (our dump already shows 56): `sleep_time`, `interrupt_mask`, `resources_used`, ..., `wakeup_reason`, `pending_interrupts` | Linux writes the first two, modem the last two |
| Doorbell | write 1 to `0xac100400 + 4 * 5` (SMSM) | Linux |

`smemdump` (new decode in this branch) prints words 0 to 7 and item 334, read
only. On this phone words 0 and 1 are known (apps `0`, modem `0x08010029`);
**words 3 and 6 and item 334 have never been read**: that is step 2 of the plan.

### The order in `msm_sleep()` (power collapse, source)

1. Wait until the master word shows `RUN` (previous sleep ended cleanly).
2. Write `sleep_time` (units of 1/32768 s, at most `0x6DDD000`, that is 3515 s,
   about 58 minutes) into item 334.
3. Write `interrupt_mask` (which wake-up interrupts the modem must watch) and
   clear `pending_interrupts`.
4. Slave word: clear `RUN`, set `PWRC` (or `PWRC_SUSPEND`). Ring the SMSM
   doorbell.
5. Wait up to 100 ms for the master word to show `RSA`. On timeout: abort,
   restore (step 14).
6. Check that no interrupt is pending; if one is, abort. Disable every VIC
   input except `INT_A9_M2A_6` (the modem's "wake up" interrupt).
7. Write `APPS_CLK_SLEEP_EN` (`0x1b` on QSD8x50) and `A11S_PWRDOWN = 1`
   (CSR + `0x11c` and `0x440`).
8. Lower the CPU clock (HD2 board file: `power_collapse_khz = 245000`).
9. Put the reset vector at physical address 0 (`ldr pc, [pc, #-4]` and the
   address of the resume code at address 4), save the CPU state and registers
   (`idle-v7.S`: cp15 control, TTBR0/1, DACR, PRRR/NMRR, ACTLR, **L2CR1**, VFP),
   flush the data cache, switch the caches off, `wfi`.
10. The modem sleeps the whole chip, wakes it when something in
    `interrupt_mask` happens (or `sleep_time` runs out) and restarts the core
    at the reset vector. Resume code rebuilds the MMU and returns.
11. Restore the CPU clock and the VIC registers.
12. Slave word: clear `PWRC`, set `WFPI`; wait for the master `RUN` or
    `PWRC_EARLY_EXIT`.
13. Read `pending_interrupts` and re-raise those interrupts by software
    (`VIC_SOFTINT`), because the VIC lost them.
14. Slave word back to `RUN`. Resync the timer from the modem's slow clock
    (SMEM item `SMEM_SMEM_SLOW_CLOCK_VALUE`, `timer.c`). Give the SMD channels
    a fake interrupt (`smd_sleep_exit()`).

### Where the danger is

- **Reset vector at physical 0.** The old kernels write there on every sleep.
  In our device tree, `0x00000000..0x00100000` is the reserved, no-map
  `appsbl` region, so it is not ours to write blindly; what the UEFI or the
  modem keeps in that megabyte is **unknown**. Reading it first is a safe step
  (section 8, step 2).
- **No mainline code for the Scorpion restart.** Mainline ARM has
  `cpu_suspend()` and `cpu_v7_do_suspend/resume`, which save the usual cp15
  registers, but not the Scorpion L2 control register (`p15, 3, c15, c0, 3`),
  the early Scorpion CPU setup (`__cpu_early_init` in the old tree) nor the
  VFP. That is the main piece of code to write (deduced from `idle-v7.S`).
- **Timer.** The DG timer (our clock source) is not known to run in a power
  collapse; the old kernel re-syncs from the modem. Without that, time after
  the sleep is wrong (section 5).
- **Interrupts.** The VIC loses its state; the modem remembers only what is in
  `interrupt_mask`, and only 32 inputs have a bit (`irq.c` `msm_irq_to_smsm`).
  GPIO groups are "fake" inputs: the old `gpio.c` also programmes the GPIO wake
  bits, which was **not read** for this note. Linux's VIC driver here
  (`irq-msm-vic.c`) has the shadow registers and the wake bookkeeping but not
  the `enter_sleep` / `exit_sleep` functions.
- **Apps never announced itself.** Apps SMSM word 0 is `0` on this phone: the
  old kernels set `INIT SMDINIT RPCINIT RUN` there and zero word 3 at start
  (`smd_core_init()`). The AT channel worked without it, but whether the power
  handshake works without it is **unknown**.
- **What makes the modem reset the apps?** The public code shows nothing that
  does: the apps-reset commands (`PCOM_RESET_APPS`, `PCOM_RESET_CHIP`) are
  issued by Linux, and the modem's own failure shows as `SMSM_RESET` in word 1.
  The old kernels also served RPC calls from the modem (`dog_keepalive`
  program `0x30000015`, `time_remote_mtoa` `0x3000005d`); our kernel serves
  none. Whether the modem times out on that is **unknown**; do not conclude
  either way.
- **Proof that it can go wrong here:** the September deep sleep of the older
  project hung (section 2).

Mainline equivalents, for the record: `drivers/soc/qcom/smsm.c` exists but uses
another layout (TELEPHONY.md section 8 says why); there is no `suspend_ops`
for this SoC; `cpuidle-qcom-spm.c` and `qcom_pm_collapse` are for the later
Krait family, with a secure-monitor call that does not exist here.

## 5. The clock

### Facts

- No RTC: 1970 at boot. Whoever sets the time is a service or the shell.
- **The kernel does not count the time spent in suspend-to-idle** (deduced
  from `timer-qcom.c`: the clock source `dg_timer` has no
  `CLOCK_SOURCE_SUSPEND_NONSTOP` flag and there is no persistent clock). After
  a sleep the wall clock is late by the sleep time. Fixing that needs either a
  source that runs during the sleep (the DG counter does, in suspend-to-idle,
  deduced; it wraps every 894 s) or the network.
- The modem's clock is reachable through ONC RPC program `0x30000048`
  (`time_remote`): procedure 7 `GET_JULIAN` (request: one word "pointer not
  null" = 1; reply: a "present" word and seven words year, month, day, hour,
  minute, second, day of week) and 6 `SET_JULIAN`
  (source: `drivers/rtc/rtc-msm7x00a.c`). Versions tried by that driver:
  `0x00040000` then `0x00010000`; this modem announces `0x00010002`
  (`AUDIO.md`). The old driver's alarm is virtual: it shortens the next sleep
  (`msm_pm_set_max_sleep_time`), which is the same modem sleep timer as in
  section 4.
- `PCOM_SET_RTC_ALARM` (proc_comm command 13) exists in the command list. No
  public code that uses it was found and its arguments are **unknown**: do not
  call it.
- **The RPC freeze is not explained.** The one call that was made was
  procedure 0 (NULL) to `0x30000048`, destination address 0 / 1 taken from the
  announcement. Candidate causes, none checked: the apps never announced itself
  in SMSM; control messages from the modem were left unread in the RPCCALL
  FIFO after the tool exited; the destination was wrong; the modem reacts to
  the call by something that stalls its clock service. `AT+CFUN?` gave the same
  signature, so it may be one modem-side stall that can be triggered by any
  request that wakes a sleeping part of the modem.

### Options, safest first

| Option | Risk | What it gives |
|---|---|---|
| A. Saved time file restored at boot (fake-hwclock) | none (no hardware) | never 1970; wrong by the time the phone was off |
| B. Network time at boot | none | right time, needs Wi-Fi (about 70 s after boot) |
| C. Chrony as the network client | low (a daemon) | slewing, drift file, step after a sleep; duplicates B |
| D. Modem clock by RPC `GET_JULIAN` | **may freeze** | right time without network, also after reboot; needs a kernel RPC client or a very careful tool |

**Default proposed: A + B.** B already exists in the shell
(`cheip-shell.initd` runs `busybox ntpd -q` when the year is below 2026 or
every 6 hours, and respects the "set time automatically" switch through the
`manual-time` flag). Adding chrony would give two programs adjusting the same
clock and ignore that switch, so it is **not added**. Alpine's chrony package
already ships a fitting configuration (`makestep 1.0 3`, drift file,
`confdir`); when it is wanted it is `apk add chrony; rc-update add chronyd` and
nothing else. After a long sleep `cheip-sleep` calls `chronyc makestep` when
`chronyd` runs.

### What this branch adds for A

- `pkg/htc-leo-clock` (script): `restore`, `save`, `watch`, `advance SECONDS`.
  Restores `max(saved time, 1 Jan 2026, date of the installed service file)`,
  only forwards, never back; saves every 10 minutes and at a clean stop; uses
  the **same file** as the shell (`/var/lib/cheip/last-time`, seconds since
  1970), so the two never disagree.
- `pkg/htc-leo-clock.initd`: OpenRC service in the **boot** runlevel
  (`need localmount`, before the network and the shell).
- `pkg/APKBUILD` (pkgrel 11) and the post-install enable it. Nothing talks to
  the modem.
- Checked on the PC only: `sh -n`, and a run with a fake `date` (restore from
  the floor, restore from the file, no save below the floor, `advance` with a
  limit of one day).
- Limit: after a hard reset or a battery pull the saved time can be up to 10
  minutes old (the shell saves at most every 30 minutes when the screen is
  off); after a long power-off it is the time of the last save until Wi-Fi is up.

## 6. Wake sources and how the shell triggers sleep

### From the shell (read-only study)

`shell/src/ctl_sleep.rs` runs a 5 s timer. It asks for sleep when, all together:
the helper file `/usr/libexec/cheip/cheip-sleep` exists; the screen has been off
and untouched for 30 s; there is no call, ringing, music, navigation, update,
kept Android app or Novagram call; the pref `autosleep` is not `0`.
The length is the time to the next alarm or calendar reminder, minus 30 s,
at most 3600 s (the modem's own limit is 3515 s), and it does nothing when
that is under 60 s. It then runs `cheip-helper sleep SECONDS`
(`system/cheip-helper`), which `exec`s `cheip-sleep SECONDS` as root. The
helper may refuse (exit 3); the shell asks again 30 s later. When the helper
returns, the shell counts its quiet time again. Separately,
`ctl_wl::standby()` is just the flag "screen off" (`SCREEN_OFF`): while it is
set, `standby_enter()` pauses the apps and freezes Android, the shell's own
timers check it, and `cheip-helper ui off` lowers the CPU floor. None of that
writes to the kernel's sleep interface; only `cheip-sleep` does.

The Mi MAX 3 helper (`devices/xiaomi-nitrogen/.../cheip-sleep`) is the model.
**This branch's HD2 version is `pkg/cheip-sleep.not-installed`**: same checks
(switch-off file, screen on, cable, sound, torch, package install, modem), then
`echo freeze > /sys/power/state` in slices of at most 10 minutes with the
alarm armed, adds the slept time to the clock, and refuses to sleep when there
is no alarm driver (the shell's alarms would be missed) unless the file
`/var/lib/cheip/sleep-no-alarm` exists. Checked with `sh -n` and a run against
a fake `/sys` tree on the PC (refusals, a normal slice, the call to the clock
helper). It is **not** in the APKBUILD: with the file installed the shell would
start sleeping the phone by itself.

### Wake sources

| Source | Suspend-to-idle | Power collapse | State |
|---|---|---|---|
| Power key (GPIO 94, `gpio-keys`) | yes, patch 0072 | needs the GPIO wake bits programmed for the modem (old `gpio.c`, not read) | s2idle: **untested** |
| Other keys (volume, call, home...) | no: the matrix-key driver has no wake-up flag | same | could be added with `wakeup-source`, driver not read |
| Alarm / reminder | yes with patches 0076/0077 (timer match, interrupt 8) | the modem's `sleep_time` timer, up to 3515 s | **untested**, a safe outside-suspend test exists |
| USB cable plug | **no path**: patch 0001 forces "session valid", so the controller never sees VBUS change; the charger driver polls a modem word every 2 s on a freezable work queue | no | unknown whether the modem rings SMSM on cable events |
| Charger state (full, unplugged) | no (same polling) | no | idem |
| Modem ring (call, SMS) | no: the modem interrupt VIC 0 cannot be taken by Linux ("irq 0"), VIC 5 (SMSM) is not requested | the modem watches the mask and wakes the phone itself | needs a kernel SMD driver with interrupts, `0091` polls |
| Touch screen | not marked; its interrupt is a GPIO | same | driver not read for wake support |
| Wi-Fi (wake on LAN/WLAN), Bluetooth | no host-wake handling | no | the device tree has the Wi-Fi host-wake line, no driver support known |
| Headset jack, proximity | no | no | not read |

For a phone that must ring on a call, suspend-to-idle without a modem wake path
is **not acceptable as the default**: the helper refuses to sleep while the
modem channel driver is loaded or ModemManager has a modem. Until the modem
can wake the phone, sleeping is for "screen off and nothing expected".

## 7. What this branch contains

| File | What |
|---|---|
| `devices/htc-leo/POWER.md` | this note |
| `pkg/htc-leo-clock`, `pkg/htc-leo-clock.initd`, `pkg/APKBUILD`, `pkg/cheip-device-htc-leo.post-install` | the saved-time service (enabled), pkgrel 11 |
| `pkg/cheip-sleep.not-installed` | the HD2 sleep helper, **not installed** |
| `tools/power-probe.sh` | one read-only command that prints clock, sleep states, cpuidle, wake-up sources, interrupts, battery, charger and the modem handshake words |
| `tools/smemdump.c`, `tools/smem_layout.h` | new read-only decode of SMSM words 3 and 6 and of item 334 (checked against a synthetic dump on the PC) |
| `kernel/pending/0076`, `0077` | wake-up alarm driver and its disabled device-tree node, off by default |

No blob, no key. No file here sends anything to the modem.

## 8. Ranked plan

Marks: **[study]** safe, nothing runs on the phone; **[test]** a phone test with
low risk; **[may freeze]** may hang the phone, the owner must be there to hold
the power key (the battery is removable).

1. **[study] Done:** the old kernels' sleep path, the wake mask, the RTC driver
   and the clock options (sections 3 to 6).
2. **[test, read only] Look first.** On the phone, as root, with the new tools
   (copy `power-probe.sh` and a rebuilt `smemdump`; both only read):
   `sh power-probe.sh > /run/probe-before.txt; smemdump --peek >> /run/probe-before.txt`.
   Also read the reset-vector page once: `devmem 0x00000000 32` and
   `devmem 0x00000004 32` if `devmem` is available and `/dev/mem` allows it
   (it may refuse: `STRICT_DEVMEM`; that is fine, skip it). Send the file back.
   This gives, for the first time, SMSM words 3 and 6, item 334, the cpuidle
   `s2idle` counters and the wake-up sources list.
3. **[test] Clock service.** Next image (device package 11 or later). After
   boot: `rc-service htc-leo-clock status`, `date`, `cat /var/lib/cheip/last-time`.
   Then `reboot -f` (unclean on purpose) and check the date did not go back
   by more than about 30 minutes and is not 1970. Wait for Wi-Fi and check
   that the shell's network time corrected it. Pull the cable and battery once
   and check again.
4. **[test] Baseline power, M0 and M1** (section 3), battery only. The
   measurement needs no kernel change. Reading ACR: with the i2c tool from the
   ESP `/tools` read registers `0x10` and `0x11` of the device at address
   `0x26` (the driver owns the address: use the tool's force option, and only
   address `0x26`, never a bus scan: the bus is known to lock up when an
   address does not answer).
5. **[may freeze] `clk_sleep_mask` 27, then 31:**
   `echo 27 > /sys/module/cpuidle_qsd8250/parameters/clk_sleep_mask`, watch
   `current_now` for 2 minutes, `echo 0` to go back. The old notes list this as
   "freeze risk, no way to measure on cable". Do it only with the owner there
   and after step 4.
6. **[test] Wake alarm, outside suspend.** Needs a kernel with 0076 and 0077
   (modules: `CONFIG_QCOM_HTCLEO_WAKEALARM=m`) and the node set to `okay`.
   Then `modprobe htcleo-wakealarm` (it is a module) and:
   `W=$(ls -d /sys/bus/platform/drivers/htcleo-wakealarm/*/ | head -n 1)`,
   `cat $W/hz $W/counter`, `echo 2000 > $W/wake_after_ms`, wait 3 s,
   `cat $W/fired` (expect 1) and `grep -i wake /proc/interrupts`. Also check
   that the counter advances 4.8 million per second (compare two reads with a
   stopwatch). The only thing written is one match register. If `fired` stays
   0 the interrupt 8 is not wired as expected: stop there, nothing else breaks.
7. **[may freeze] First real suspend-to-idle**, from a script in `/run`:
   1. `echo platform > /sys/power/pm_test; echo freeze > /sys/power/state;
      echo none > /sys/power/pm_test` (resumes after 5 s by itself).
   2. Then the real one, detached, cable plugged for the first try:
      ```
      cat > /run/s2.sh <<'EOS'
      W=$(ls -d /sys/bus/platform/drivers/htcleo-wakealarm/*/ | head -n 1)
      sync
      { date; cat $W/counter; echo 30000 > $W/wake_after_ms
        echo freeze > /sys/power/state
        date; cat $W/counter $W/fired
        cat /sys/devices/system/cpu/cpu0/cpuidle/state0/s2idle/usage
        dmesg | tail -n 60; } > /run/s2.log 2>&1
      EOS
      nohup sh /run/s2.sh >/dev/null 2>&1 &
      ```
      Expect: the USB link drops, the phone is back in about 30 s, the counter
      difference divided by 4800000 is about 30, `fired` is 1, the `s2idle`
      usage is 1 or more. If it is not back after 2 minutes press the power
      key; if still nothing, hold the power key or pull the battery. After a
      hang do not repeat: `/run/s2.log` is lost (it is in RAM), so write down
      what the screen and the LEDs did and report that.
   3. If it works, repeat with the power key as the wake-up (no alarm) and
      then on battery.
8. **[test] Time and helper by hand.** Run `htc-leo-clock advance` and the
   sleep helper manually: copy `cheip-sleep.not-installed` to
   `/run/cheip-sleep`, `touch /var/lib/cheip/sleep-plugged` for the cable, and
   `/run/cheip-sleep 120`. Check `/var/log/cheip-sleep.log` and that the date
   moved forward by about the sleep time.
9. **[test] Let the shell sleep the phone:** only after step 8, install the
   helper as `/usr/libexec/cheip/cheip-sleep` by hand (not in the package).
   Watch a day on battery with the screen off, then write the number.
10. **[may freeze, deferred] Wake by the modem.** Needs: an interrupt-driven
    SMD driver (VIC 0 cannot be taken today), the irq marked wake-up only when
    the channel data is an incoming call or message, the modem answering
    without the apps SMSM words. Needs the modem tests of `TELEPHONY.md` first.
11. **[may freeze] Modem clock by RPC.** Only with the owner there, with a tool
    that keeps reading the RPCCALL FIFO the whole time, a ping check, sends
    one `GET_JULIAN` (procedure 7, request one word `1`) after the apps SMSM
    word 0 has been announced, and never sends a NULL call. If the phone
    freezes again, stop: the cause is then not the procedure number.
12. **[may freeze, last] Real power collapse.** Stages: (a) apps announces
    itself in SMSM word 0 (one write, then watch the modem for a minute);
    (b) write item 334 and word 3 to ask for `PWRC`, read `RSA`, and then
    **abort at once** without touching the core (the old "enter failed" path):
    this tests only the modem side; (c) read the reset-vector page; (d) the
    whole sequence with a 5 s `sleep_time`, power key as the wake-up, with the
    CPU state save and restore compiled out first (a plain WFI at that point);
    (e) the real collapse. Each stage in its own boot.

## 9. Open questions

- The size of the saving of suspend-to-idle against plain idle (step 4 and the
  runs M0 to M3).
- Whether the DG counter really runs during suspend-to-idle and whether
  interrupt 8 is the DG match interrupt on this chip (steps 6 and 7).
- What the modem does when it sees apps word 0 equal to 0 and apps going to
  sleep without telling it.
- The cause of the `AT+CFUN?` and RPC NULL freezes (modem stall, or userspace
  stall on the SD card?). The phone answered ping both times and only sshd
  died: a look at `dmesg` over a second link (Wi-Fi) next time would tell if
  the SD card stalls (`mmc1: error -110`).
- Whether the modem rings SMSM on a cable event (a charger wake path).
- The exact value for `APPS_CLK_SLEEP_EN`: `0x1b` (Code Aurora, QSD8x50) or
  `0x1f` (the note in patch 0070).
- Wake handling of the touch driver, the matrix keys and the Wi-Fi host-wake
  line.

## 10. What to send back after the phone steps

The output files of steps 2, 4, 6 and 7, plus `dmesg | grep -i -E "wake|suspend|PM:"`
and `cat /sys/power/suspend_stats/*`.

## 11. Sources

Public kernel sources read for this note (Code Aurora, `android-msm-2.6.35`,
`https://android.googlesource.com/kernel/msm/+/refs/heads/android-msm-2.6.35/`):
`arch/arm/mach-msm/pm.c`, `irq.c`, `smd.c`, `smd_private.h`, `idle-v7.S`,
`timer.c`, `proc_comm.h`, `rpc_server_time_remote.c`,
`rpc_server_dog_keepalive.c`, `include/mach/memory.h` (reset vector `0x0`),
`drivers/rtc/rtc-msm7x00a.c`. Mainline-style code of this port:
`drivers/irqchip/irq-msm-vic.c`, `drivers/clocksource/timer-qcom.c`,
`drivers/pinctrl/qcom/pinctrl-qsd8250.c`, `drivers/mfd/msm-proc_comm.c`
(tree `HTC-Leo-Revival-Project/linux`, commit `1bf29457`, branch
`winceclocks`). Alpine packaging: `main/chrony` at
`https://gitlab.alpinelinux.org/alpine/aports/`, OpenRC `init.d/swclock.in` at
`https://github.com/OpenRC/openrc`. Project files: `TELEPHONY.md`, `AUDIO.md`,
`kernel/0070..0073`, the shell files named in section 6, and the notes of the
older project kept outside git (`work/ref/akprof_status.md`,
`akprof_dmesg-ics-working.txt`, `board-htcleo.c`).

## 12. Results on the phone (1 Jan 2027, images 15 and 16)

- `pm_test platform` with `freeze`: passes (5 s), modem and disk unharmed.
- Wake-up alarm module (image 16): `hz` 4800000, the counter advances
  9 632 632 in 2.0 s, and an alarm of 2 s fires (interrupt 8 count 1).
- **First real suspend-to-idle** (`echo freeze > /sys/power/state`, 30 s alarm):
  the phone went to sleep (USB gone), the counter kept running through the
  sleep (it crossed a 32 bit wrap and matched the 1775 s elapsed), and a short
  press of the power key woke it at once: screen on, shell back, ssh back,
  modem and Wi-Fi state unchanged. `suspend_stats`: success 1, fail 0.
  After the wake: `mmc1: error -110 doing runtime resume` (the known line, the
  card layer; the root file system kept working) and one `i2c bus error
  0x43c8` at suspend, also known.
- **The alarm did not wake it.** Cause found in the log: the second alarm
  fired at once, at the moment of arming (`wakeup_sources` last change equals
  the suspend entry time, `fired` 2), because the first test had left an edge
  pending in the VIC, delivered as soon as the line was enabled again. The
  driver then counted it as the alarm and disarmed itself; the suspend had no
  alarm. Fix (patch 0076, image 17): the handler only accepts the interrupt
  when the counter has really gone `ticks` past the arming value.
- `cpuidle` shows `s2idle usage=0` for the only state (WFI has no s2idle
  callback): the core uses the default idle call. The sleep is a plain WFI with
  user space frozen, not a power collapse. Its power draw was not measured.

### Image 17 (1 Jan 2027): alarm and helper

- Two alarms in a row (1.5 s each) now behave: the second stays armed until its
  time (`armed=1` 0.3 s after arming, `fired` 2 after it passed).
- **Suspend-to-idle with the alarm works without anybody touching the phone:**
  `echo 30000 > wake_after_ms; echo freeze > /sys/power/state` slept 30.1 s by
  the kernel log (`suspend entry` 129.71, `Restarting tasks` 159.85), 32.0 s by
  the driver counter (153 733 846 ticks at 4.8 MHz, includes the few seconds of
  the script), woke by itself, ssh back after 35 s, Wi-Fi and modem untouched.
- `cheip-sleep 120` by hand (helper copied to `/run`, `sleep-plugged` touched,
  screen blanked with `bl_power 4`): slept 120 s, alarm fired once, helper exit
  0, log line "awake after about 121 s (alarm fired 1, status 0)". **Bug found:**
  the date jumped 243 s instead of about 125 s, because the kernel already
  counts the sleep (clock source `dg_timer` keeps running; the first test had
  shown +1776 s for 1775 s asleep) and the helper added the same seconds again
  with `htc-leo-clock advance`. The helper now only saves the date. The
  `advance` command of `htc-leo-clock` stays for other uses.
- Not measured: the power draw in sleep. It needs the phone on battery with no
  cable, so no ssh; the owner has to read the battery level (or `current_now`
  on the screen) before and after a known sleep.
