# HTC HD2: the three freezes when talking to the modem, and a safe way to find the cause

Written 31 Dec 2026 on branch `agent/freeze`, **from the sources and the notes only.
Nothing in this note was run on the phone.** Facts from the phone's own notes are
quoted as "reported"; facts from code are quoted with the file; everything else is
marked **guess**.

## 1. Short version

- All three freezes came right after we sent something to the modem, but two
  different things froze (see section 2): on 23 Dec the whole phone (ping dead,
  then it came back by itself); on 29 Dec only user space (ping alive, new ssh
  logins stuck). The image of 29 Dec has patch 0090 (proc_comm gives up after
  2 s), the one of 23 Dec did not. That fits **one** cause with two faces:
  the modem stops answering the proc_comm mailbox, and Linux either spins for
  ever with interrupts off (before 0090) or gets errors from every clock call
  (after 0090), which most likely kills the SD card, the root file system and
  with it every new process. Still a **guess**: nobody could read the kernel log
  after the freeze.
- **A real bug was found in `rpcprobe` (the third freeze).** The Android kernel's RPC
  router puts a 4-byte "pacmark" in front of every RPC message
  inside a DATA frame. Our NULL call did not have it, so it was not a valid
  frame (section 4). The freeze of that call may simply be a malformed frame, not
  a property of `time_remote_atom`. `rpcprobe` now adds the pacmark and sends
  nothing without `--send`.
- `AT+CFUN?` is in both AT freezes (the seven-query run of 23 Dec contained it
  too). It is now held back by the AT filter.
- The image cannot show us a freeze today: the soft-lockup and hung-task detectors
  are compiled out, there is no netconsole, no serial console. What it does have
  is enough for a good protocol: an already open ssh session, SysRq, PSI,
  RCU stall warnings (21 s), ramoops. Section 6 and 7.
- New in this branch: `tools/freezewatch.c` (1 Hz heartbeat to the PC with "canaries"
  that tell the causes apart), `tools/freezewatch-recv.py` (PC side, also pings the
  phone and checks the ssh banner from outside), `rpcprobe` fixed and made
  safe, `pkg/sysctl-htc-leo-freeze-debug.conf` (inactive until switched on),
  `kernel/pending/config-additions.freeze-debug` (for a debug image).

## 2. What happened

| # | When | What we did | What was seen | Image |
|---|---|---|---|---|
| 1 | 23 Dec | `smdat` closed the DS channel after each run (modem stayed CLOSING), second run sent 7 queries in one go: `AT+CGMR AT+CPIN? AT+CFUN? AT+CREG? AT+CSQ AT+COPS? AT+CGATT?` | ssh and ping dead, USB gadget still enumerated, no pstore; **the phone came back by itself** (uptime reset) | 7, no patch 0090 |
| 2 | 29 Dec | kernel tty driver `htcleo_smd_tty` + `smdtty-filter`, about 35 read-only queries OK, then `AT+CFUN?` | ping answered, sshd stuck at "banner exchange" for more than 3 min, hard reset | 12, with 0090 |
| 3 | 29 Dec | user space `rpcprobe` (tty module NOT loaded): RPCCALL opened, HELLO exchanged, 37 servers announced, then one NULL call to `0x30000048` v `0x00010002` at 0/1 | frame printed, then same as 2 | 12 |

The boot after freeze 2, with the same list of queries but without `AT+CFUN?`,
did not freeze (CREG?, CPIN?, COPS?, CGATT?, restart of the filter, rmmod/modprobe, a 4 minute soak).
Sources: `TELEPHONY.md` sections 3, 5 and 12, `AUDIO.md` step B, the memory notes of 23 and 29 Dec.

Things that were **not** recorded and would have settled most of this: the
uptime at the freeze, `dmesg` after the freeze, whether a session that was
already open still answered, whether the answer to `AT+CFUN?` arrived before the
freeze. The protocol below records all of them.

## 3. What the code says (facts, with the file)

1. **proc_comm** (`drivers/mfd/msm-proc_comm.c` of the kernel tree): every clock
   enable/disable of every driver goes through it; it spins with
   `spin_lock_irqsave` until the modem answers. Original: no limit. Patch
   `kernel/0090-*` (in the APKBUILD, so in image 12): gives up after 2 s, prints
   `msm proc_comm: modem did not answer (...) app cmd=... modem status=...`, then
   fails every call at once for 10 s.
2. The Android downstream `arch/arm/mach-msm/smd.c`
   (android.googlesource.com/kernel/msm, branch android-msm-2.6.35): when the
   modem sets `SMSM_RESET` in its SMSM word, `handle_modem_crash()` prints
   `ARM9 has CRASHED`, calls the reset hook, and otherwise spins with the comment
   "in this case the modem or watchdog should reboot us". So on these phones a
   modem crash is meant to end in a chip reset by the modem side. That is also
   what freeze 1 looked like ("came back by itself"). **Reading of the source;
   nobody checked that this firmware does it.**
3. The same file: at init the apps side writes `SMSM_INIT | SMSM_SMDINIT |
   SMSM_RPCINIT | SMSM_RUN` into its SMSM word. Our Linux writes nothing there
   (apps word is 0; `smemdump` prints "nobody has told the modem that Linux is
   running"). Whether the modem minds is unknown (hypothesis H5).
4. The modem to apps interrupts (VIC 0 for SMD, VIC 5 for SMSM) are not used by
   our kernel (`TELEPHONY.md` section 6): the modem can write things Linux never
   sees.
5. Reboot paths (`drivers/power/reset/msm-poweroff-proc_comm.c`): restart = a
   proc_comm `PCOM_RESET_CHIP` followed by `for (;;);`, power off =
   `PCOM_POWER_DOWN`. **Both need the modem to answer.** With a dead modem a
   `reboot`, SysRq `b` or `kernel.panic=N` does not reboot the phone: after 2 s
   the proc_comm call fails and the handler spins. There is no watchdog node in the
   device tree (`CONFIG_QCOM_WDT=y` is compiled in but nothing binds it). The old
   project (notes in `work/ref/akprof_status.md`, kernel 3.0 started from
   Windows Mobile) wrote that `reboot` from the power menu hung even with a live
   RPC router and only a battery pull worked; that was another boot chain, so it
   is only a warning. The long power press does reset this phone (the user does
   it).
6. Kernel config (`kernel/config-htc-leo.armv7`): PREEMPT on, HZ 100, PSI on, SysRq
   fully enabled (`MAGIC_SYSRQ_DEFAULT_ENABLE=0x1`), `RCU_STALL_COMMON` with a
   21 s timeout, ramoops backend with a 256 KiB console zone at `0x2ffc0000`
   (registered at every boot in the logs of 18 Dec), `PANIC_TIMEOUT=0`.
   **Off:** `SOFTLOCKUP_DETECTOR`, `DETECT_HUNG_TASK`, `WQ_WATCHDOG`, `NETCONSOLE`,
   `U_SERIAL_CONSOLE`, `SCHEDSTATS`. The only console is `console=tty0` (the
   screen).
7. cpuidle (patch 0070/0071): one state, plain `wfi`. The option that writes the
   Apps clock sleep register (`clk_sleep_mask`) is 0 unless somebody writes it;
   the notes say it was never tried. `freezewatch` prints its value at start.
8. `rpcprobe` (first version) built the DATA frame as header + RPC message. The
   Android kernel's `smd_rpcrouter.c` (`msm_rpc_write`, `do_read_data`) and
   `smd_rpcrouter.h` build it as header + **pacmark** + RPC message, with
   `size` counting the 4 pacmark bytes and
   `PACMARK = len | mid << 16 | first << 30 | last << 31`. The old project ran with
   that router against the same modem (44 services, sound worked), so the
   format is the right one for this firmware. Control frames (HELLO, NEW_SERVER)
   have no pacmark, which is why the handshake worked.

## 4. The pacmark finding, in numbers

The first `rpcprobe` sent a 32-byte header with `size = 40`, then the RPC
message, whose first word is the transaction id `0x5a5a0001`. The modem router
reads the first word of a DATA frame as the pacmark: length 1, message id
`0x5a`, neither first nor last, while the frame says 40 bytes follow. A valid
frame has `0xc0010028` there (one fragment, mid 1, 40 bytes) and `size = 44`
(`rpcprobe --dry-frame 30000048 00010002` prints it, no hardware touched).
What the modem does with such a frame is unknown (**guess**: an assertion in its
router task, or a task that waits for the rest of a fragment that never comes).
Either way the third freeze cannot be used as evidence about `time_remote_atom`
until the call is repeated with a correct frame. The other open details of the
frame (source address `1/0x40`, no `confirm_rx`) follow the same source and are
believed fine.

## 5. Hypotheses

Ranking is my judgement from the evidence below, not a measurement.
"Test" says what in the protocol tells it from the others.

| Rank | Hypothesis | For | Against | Test |
|---|---|---|---|---|
| 1 | **H1. The modem stops serving proc_comm** (crash, hang, or busy for a long time). Without 0090: all clock calls spin with irqs off (freeze 1, total). With 0090: clock calls fail after 2 s, drivers misbehave, SD/root fs stall, user space dies while the USB net (clocks already on) lives (freezes 2 and 3) | The signature of 1 versus 2/3 differs exactly by the presence of 0090. Every freeze followed a write to the modem. Freeze 1 "came back by itself", the way downstream expects after a modem crash (section 3.2). `TELEPHONY.md` s3 and notes: disabling clocks or unbinding mmc froze the phone before. The SD card clock goes through proc_comm. | No self-reset in 3 min on 29 Dec. Nobody saw the `did not answer` line. USB stays alive, so its clock is not gated: fine, but it also means only some clock calls would fail. | kernel line `msm proc_comm: modem did not answer`; `pcom=` words and `smsm=... MODEM-RESET!` and `diag=yes` in the heartbeat; `smemdump` |
| 2 | **H2. The SD card / root file system stalls**, by itself or as a consequence of H1 | Reported: `mmc1: tried to HW reset card, got error -110`, root fs read-only at 271 s on one boot, i2c/mmc errors on runtime resume (PM ladder), "SD init -110 sometimes". A stuck root fs gives exactly "ping works, sshd forks but never sends a banner, existing sessions that need no disk still work". | Three freezes each right after a modem step; but the time since boot of each freeze was not recorded, so the coincidence cannot be weighed. | canary `read` (O_DIRECT read of the root device) and `exec`, `psi_io`, `blk=` (tasks in D state), kernel lines `mmc1:` / `I/O error`, SysRq w |
| 3 | **H3. A malformed frame upsets the modem** (freeze 3 only) | Section 4: the frame was invalid by the Android source. It was the first RPC call ever sent. | Cannot explain freeze 2 (AT channel, nothing malformed). May just be one way to reach H1. | Repeat the NULL call with the fixed frame, last, own boot. If it passes: H3. If it freezes too: not the frame. |
| 4 | **H4. `AT+CFUN?` itself** makes the modem busy or stuck (feeds H1) | In the seven-query list of freeze 1 and right before freeze 2. The other read-only queries (CGMI, CGMM, CGMR, CSQ, CREG?, CPIN?, COPS?, CGATT?) were fine on two boots. | A read of the phone-function state should be harmless; unknown what the HTC firmware does behind it (**guess**: it asks other modem tasks, maybe through RPC to the apps side, which never answer). | Send it last, alone, on its own boot, with everything recording (step 8) |
| 5 | **H5. The modem leaves the apps in a state Linux does not handle** (SMSM bits, VIC 0 and 5 not served, apps SMSM word 0 instead of `RUN`) and blocks on it | Downstream sets `INIT|SMDINIT|RPCINIT|RUN` (section 3.3); we never do. Masked modem interrupts mean we cannot see requests. | DS and the RPC handshake work with the word at 0 for dozens of exchanges. No sign of it in any record. | `smsm=` words over time (changes at the moment of the freeze), `MODEM-RESET!` |
| 6 | **H6. Interrupt storm** from a level line stuck high after the modem acts | Matches the signature: soft-irqs (ping) keep running, a single CPU is starved | No known line. Would print an RCU stall after 21 s (nobody looked). The modem has no known link to the wake/level lines we use. | `irq{...}` deltas, `STORM!`, `late=`, `cpu[... hi.. si..]`, K lines `rcu:` |
| 7 | **H7. A kernel loop with preemption off** in one of our drivers | Same signature as 6. Our drivers poll (smd tty worker, i2c recovery). | Freeze 3 had no tty module loaded. The poll worker's loops are bounded (10 passes, `usleep_range`). RCU stall would print. | RCU stall line, `late=` of the real-time heartbeat, soft-lockup detector (needs the debug image) |
| 8 | **H8. Memory exhaustion** | 448 MB only; zram | The tools use kilobytes; no link to the modem; no OOM seen. | `mem[...]`, `psi_mem` |
| 9 | **H9. Clock or bus change by the modem** (EBI1/AXI/CPU clock) slows everything | The modem owns the clock regimes | Ping answers; a slow phone would still log in within minutes. | `--speed` (two fixed loops, microseconds) |
| 10 | **H10. cpuidle `clk_sleep_mask`** | None: the value is 0 unless set; plain `wfi` otherwise | Never set in these runs according to the notes | `CFG clk_sleep_mask=` at start |
| 11 | **H11. Our doorbell write (CSR + 0x400) or the /dev/mem mapping** | none | The same doorbell and mapping carried more than 35 AT exchanges in two boots and the tty driver uses the kernel mapping for the same thing | none needed |

H1 and H2 are not exclusive and probably chained. A single decisive fact would
be the kernel log of a freeze: section 7 is built to get it.

## 6. What this image can and cannot show (checked in the config and the sources)

| Need | What exists | Verdict |
|---|---|---|
| Kernel messages while user space is dead | `/dev/kmsg` read by a process that is already running (`dmesg -w` in an open ssh session, or `freezewatch`, which forwards it by UDP). Needs no disk, only scheduling. | Works as long as the reader is scheduled. **Open it before the risky step.** |
| Messages from the kernel itself | `netconsole` (off), serial console on the USB cable `U_SERIAL_CONSOLE` (off), `console=tty0` = the screen only | Screen only today. Look at the screen when it freezes, but the Cheip shell may cover it. Debug image: `kernel/pending/config-additions.freeze-debug` |
| What the kernel printed before a hard reset | ramoops console zone, 256 KiB at `0x2ffc0000`, backend registered at every boot | **Unknown whether the RAM survives the power-key reset** (the notes say "no pstore" after freeze 1, but nobody says whether `/sys/fs/pstore` was mounted: `mount -t pstore pstore /sys/fs/pstore`). Test it in ladder step 2 |
| Dump of blocked tasks | SysRq `w`, enabled. Write `w` to a `/proc/sysrq-trigger` file descriptor opened beforehand (`exec 3>/proc/sysrq-trigger`, then `echo w >&3`: shell builtins, no new process) | Works if the kernel schedules the shell |
| Kernel noticing a stall | RCU stall warning after 21 s (on). Soft lockup and hung task detectors are **off** | Partial. Debug image adds the other two |
| Phone reboots itself after a panic | `kernel.panic=N`, `panic_on_oops`, `panic_on_rcu_stall` sysctls exist; but the restart handler needs the modem (section 3.5) | **Unreliable when the modem is the problem.** Worth setting anyway (it works for kernel-only bugs, and the panic text goes to ramoops). Ladder step 2 checks that `reboot -f` and SysRq `b` work on a healthy phone |
| Hardware watchdog | `CONFIG_QCOM_WDT=y`, no device tree node. The mainline driver expects the registers of this timer block at `+0x38 ... +0x5c` for `qcom,kpss-timer`/`qcom,scss-timer`; the CSR page is `0xac100000` and `MSM_TMR_BASE == MSM_CSR_BASE` in `msm_iomap-8x50.h`. | **Guess:** the layout is the same on the QSD8250, and a bite resets the board in a way UEFI can boot from. Not known. Only read with `freezewatch --wdt-regs`; do not enable a node before reading what the boot loader left (ladder step 4). |
| Where the log goes on the PC | UDP over the USB net (PC address on 172.16.42.x) | Works as long as the net driver runs, which it did in all three freezes (ping) |

Open ssh sessions survive the freeze as long as the process behind them does not
need the disk; existing shells and `dmesg -w` do not. New logins do not.

## 7. The tools added here

- `tools/freezewatch.c` (static ARM via `tools/build.sh`; builds and runs on a
  PC; checked on the PC only: heartbeat, smem fields against `fakemodem`, STUCK
  canary). **Reads only**: `/proc`, `/dev/kmsg`, the shared memory through the
  read-only mapping of `smdchan.h` (`--smem`), nothing else. One line per second:
  lateness of its own timer, load, per-second CPU split, tasks running and in D
  state (`blk`), memory, PSI, top interrupt deltas with `STORM!`, soft-irq
  deltas, optional speed probe, proc_comm words, SMSM words (`MODEM-RESET!`),
  the modem's DIAG error text, the state of DS and RPCCALL, and the canaries:
  `sched` (sleep and count), `read` (O_DIRECT read of the root device), `exec`
  (fork+exec), `write` (append + fsync; off by default because it writes the
  SD). With `--sysrq` a stuck canary triggers one SysRq `w`. `--rt` makes the
  heartbeat real-time and locks it in RAM. Kernel messages from the start of the
  program on are forwarded as `K` lines.
- `tools/freezewatch-recv.py` (PC): logs the UDP lines with the PC clock, and from
  outside pings the phone every second, connects to the ssh port every 5 s
  (kernel only) and waits for the banner (needs a forked sshd). The log shows
  in which order things died. Flushed and fsync'ed per line.
- `tools/rpcprobe.c`: pacmark fixed (section 4), nothing is written without
  `--send`, `--dry-frame PROG VERS` prints the frame without touching any
  memory, `--attach-only`, clocks (monotonic, realtime, boottime) printed
  before and after the write, stdout line buffered. It compiled on the PC;
  there is no fake RPC peer, so the frame is checked against the Android source
  by reading only.
- `tools/atfilter.h`: `AT+CFUN...` is no longer a "read-only" command (needs
  `--unsafe` / `--raw`). `test.sh` and `smdtty-test.sh` still say ALL OK.
- `pkg/sysctl-htc-leo-freeze-debug.conf`: `kernel.panic=10`, `panic_on_oops`,
  `panic_on_rcu_stall`, `sysrq=1`, `printk=4 4 1 7`. Installed (package r11) to
  `/usr/share/cheip/htc-leo/sysctl-freeze-debug.conf`, **where sysctl does not
  read it**. Switch on for one boot with `sysctl -p` on that file (or `scp` it
  from the repo and `sysctl -p` it, no new image needed).
- `kernel/pending/config-additions.freeze-debug`: soft-lockup, hung-task and
  workqueue detectors, netconsole module (dynamic). Not in the APKBUILD, no
  kernel built with it. The Kconfig names and dependencies were read in
  `lib/Kconfig.debug` and `drivers/net/Kconfig`; `netconsole` through the NCM
  gadget is a **guess** (netpoll sends with interrupts off through `u_ether`).

## 8. Protocol (the lead runs it, the phone on the desk, cable plugged in before power on)

Rule of the whole protocol: **one risky step per boot**, observe for the whole time, and
at the first alarm do the triage (section 8.3) and **do not repeat the step**.

### 8.1 Set-up (once per boot, about 5 minutes)

On the PC (build the tools with `tools/build.sh OUT` first; Fedora's firewall
may block UDP 9999 from the USB interface, your call):

```
python3 -I devices/htc-leo/tools/freezewatch-recv.py --listen 0.0.0.0:9999 \
        --phone 172.16.42.1 --log ~/freeze-$(date +%H%M%S).log
```

Copy `freezewatch`, `smemdump` (and later `smdtty-filter`, `rpcprobe`) to the
phone and into `/run` (tmpfs: they must not need the SD card later):
`scp ... user@172.16.42.1:` then `sudo cp ... /run/`.

Open **three ssh sessions before anything risky** and leave them open:

1. Session A (root), the heartbeat, in the foreground:
   ```
   findmnt -n -o SOURCE /            # the root device, e.g. /dev/mmcblk1p2
   cd /run
   echo "MARK freezewatch start" > /dev/kmsg
   ./freezewatch -d PC_IP:9999 --rt --smem --speed --sysrq --stdout -o /run/fw.log \
       --canary-read /dev/mmcblk1p2 --canary-exec /bin/true
   ```
   (PC_IP: the PC's address on the USB network, `ip route get 172.16.42.1`.)
   The first lines (`START`, `CFG ...`) show `kernel.sysrq`, `kernel.panic`,
   `clk_sleep_mask` and the command line: copy them into the notes.
2. Session B (root), the emergency shell, **prepared with builtins only**:
   ```
   exec 3>/proc/sysrq-trigger       # later: echo w >&3   (no new process needed)
   read a b c d e < /proc/loadavg; echo $a $b $c $d    # reading /proc needs no disk
   ```
   Do not start anything in it. If `cat` or `ls` hang later, you are in the
   situation of hypothesis H2: use only `echo`, `read` and `/run/smemdump`.
3. Session C, on the PC, a plain stream of the kernel log into a PC file:
   `ssh user@172.16.42.1 'dmesg -w' | tee ~/dmesg-live-$(date +%H%M%S).log`

Optionally `sysctl -p /usr/share/cheip/htc-leo/sysctl-freeze-debug.conf` (or the
file copied from the repo) in session B: panic reboot and a quiet fbcon.

### 8.2 What to log before each risky step

- The step in the log, so the PC log has a marker with the phone's clock:
  `echo "MARK step 8: about to send AT+CFUN?" > /dev/kmsg` (shows up as a `K` line).
- A snapshot: `/run/smemdump > /run/smem-before.txt` (proc_comm words, SMSM
  words, DIAG text, channel states), `uptime`, `cat /proc/interrupts` into a file in
  `/run` (the heartbeat has the deltas, this is the absolute values).
- Write down the **uptime at the moment of the step** and, after a freeze, how
  long after the step the ssh banner stopped (the PC log has it to the
  second).
- A healthy heartbeat for at least 60 s before the step: `late` under 50 ms,
  `blk=0`, no `STORM`, all canaries `ok`, `psi_io` and `psi_mem` near 0.

### 8.3 When the phone seems frozen

Do **not** reset first. The first minute is the most valuable.

1. Watch the PC log (the `freezewatch-recv.py` window). Classify with this table:

| What the log shows | Reading |
|---|---|
| `PING NO ANSWER` | whole kernel stuck: H1 without 0090, an irq-off loop |
| `BANNER NO ssh banner` while `TCP accepts` and `PHONE HB` lines continue | the kernel schedules; look at the canaries in the HB line |
| ... and `read=STUCK` | the SD card (H2, maybe from H1) |
| ... and `exec=STUCK` but `read` ok | fork/exec or memory: look at `mem[]`, `psi_mem` |
| ... all canaries `ok` | sshd specific (not disk, not scheduler): rare, look at `ps` in session B |
| `SILENT` with `PING` still answering | the real-time heartbeat itself is not scheduled: interrupt storm or a non-preemptible loop (H6, H7). Last HB lines: `STORM!`, `late=` |
| `smsm=.../...  MODEM-RESET!` or `diag=yes` or `DIAG ...` line | the modem crashed (H1 confirmed); the text says where |
| `pcom=` words stuck at `app[xxxxxxxx 00000000] mdm[...]` for several HB lines, or `K msm proc_comm: modem did not answer` | H1 confirmed (the modem does not serve proc_comm) |
| `K mmc1: ... -110` or `K ... I/O error` before the `STUCK` | H2 without H1 |
| `K rcu: ... stall` | H6 or H7: read the stack in the following K lines |

2. In session B, **builtins only**: `echo w >&3` (blocked tasks), then
   `echo m >&3` (memory). The output is in session C and in the PC log as
   `K` lines. `read a b c d < /proc/loadavg; echo $a $b $c $d`. If a plain command
   answers, `/run/smemdump` is allowed (static, from tmpfs).
3. Save: `scp` the PC log (it is already on the PC), `dmesg -w` stream file.
   On the phone `/run/fw.log` is in RAM and lost at reset.
4. Reset: first try `echo b >&3` (needs the modem: it may do nothing; wait 15 s).
   Do **not** use `s` or `u` (sync, remount) if H2 is on the table: they hang
   forever on a dead SD card. Then the long power press.
5. After the reboot, before anything else: `mount -t pstore pstore
   /sys/fs/pstore; ls -l /sys/fs/pstore` and copy any `console-ramoops*` file
   (if the RAM survived, it holds the kernel messages up to the freeze,
   including the `w` dump).

### 8.4 Ladder (harmless first, one rung per boot, stop at the first alarm)

| Step | What | Risk | Stop if | What it answers |
|---|---|---|---|---|
| 0 | PC only: `tools/test.sh`, `tools/smdtty-test.sh`, `rpcprobe --dry-frame 30000048 00010002`, build with `tools/build.sh` | none | any failure | the tools are as tested |
| 1 | Phone, set-up of 8.1 with `freezewatch` **without** `--smem`. Idle 5 minutes. Then the same with `--speed --canary-read --canary-exec`. Look at the cost: `cpu[... id]` should stay above 95% idle | none (reads /proc, one O_DIRECT read per 2 s, one fork per 5 s) | `late` over 200 ms at idle, `STORM!`, any canary STUCK at idle: that is a finding in itself (H2 or H6 without any modem action) | the baseline; whether H2 shows up with no modem traffic. If the phone freezes here, the modem is not the cause |
| 2 | Reboot paths and ramoops on a healthy phone: `echo "MARK pstore test" > /dev/kmsg`, then `reboot` (normal), then `mount -t pstore pstore /sys/fs/pstore; ls /sys/fs/pstore`. Then once more with `echo b > /proc/sysrq-trigger` (SysRq b) and `reboot -f`. Note which of them really restarts the phone and in how many seconds | low (a reboot) | a reboot hangs: hold the power key; note it: then no software path restarts the phone (section 6) | whether the ramoops console survives a reboot; which restart commands work when the modem is healthy (they cannot be expected to work when it is not) |
| 3 | `freezewatch --smem` added (read-only mapping of the shared memory, like `smemdump`). 5 minutes. Check that `pcom=` and `smsm=` are stable | very low (same reads as `smemdump`, known safe) | any `MODEM-RESET!` or `diag=yes` at idle | the normal values of the words that will be compared after a freeze |
| 4 | Optional: `--wdt-regs` (reads 6 words at CSR+0x38). The values and the question "is a hardware watchdog already armed by the boot loader" | low but **a read of registers whose layout is a guess**; skip it if you do not want it | bus error, phone freeze | whether a watchdog could be the self-reset of freeze 1 |
| 5 | Load `htcleo_smd_tty`, open the channel, send the ten queries that already passed (`AT`, `ATI`, `AT+CGMI`, `AT+CGMM`, `AT+CGMR`, `AT+CSQ`, `AT+CREG?`, `AT+CPIN?`, `AT+COPS?`, `AT+CGATT?`) one per 30 s with a `MARK` before each | low (all passed before, 2 boots) | any alarm of 8.3 | proves that the instrumentation itself does not disturb, and gives the timeline of a normal exchange |
| 6 | `rpcprobe -t 10` (listen only, fresh boot: it opens RPCCALL, which is what worked) then, in the same boot, `-H --send`: HELLO and the 37 servers (no call) | low (both happened before) | any alarm | repeats what was good before |
| 7 | `rpcprobe -t 10 -N 30000048 00010002 --attach-only` **without** `--send` (prints "WOULD SEND", writes nothing) and compare the printed frame with section 4: `size=44`, pacmark `c0010028` | none | the frame differs from section 4 | the last check before the call |
| 8 | **Own boot. `AT+CFUN?`** alone (`smdtty-filter --raw`), everything recording, marker before. Look whether the answer arrives and how the heartbeat looks for 2 minutes after | **medium-high** (froze twice) | any alarm: triage 8.3, do not repeat | H4, and (with the protocol on) which of H1/H2/H6 it is |
| 9 | **Own boot. The NULL call with the fixed frame**: `rpcprobe -t 10 -H -n 30000048 00010002 --send`, same program as the freeze, so the result compares directly | **medium-high** (froze once with the bad frame) | any alarm | H3: no freeze = the old frame was the cause; freeze again = not the frame |

Stop condition for every step from 5 on: the first of `late` > 1 s, any canary
`STUCK`, `STORM!`, `MODEM-RESET!`, `diag=yes`, `pcom=` unchanged for 5 lines
while the kernel does clock calls, `PING NO ANSWER`, `BANNER NO`, or a `K` line
with `modem did not answer`, `mmc1` error, `rcu:` stall. Then 8.3.

If step 8 or 9 is not wanted at all, the freezes can still be investigated
without the modem: step 1 on a long idle run (an hour) is the check of H2.

## 9. Honest list

Tested on a PC only: `freezewatch` (heartbeat, canary STUCK detection, smem read
against `fakemodem`, UDP to the receiver), the receiver, `rpcprobe --dry-frame`,
the AT filter change (`test.sh`, `smdtty-test.sh` ALL OK). **Nothing was run on
the phone.** `freezewatch` and `rpcprobe` were not compiled for ARM here (no
cross compiler on this machine; `build.sh` builds them in the usual container).
Checked only by reading: the Kconfig names, the Android router code (pacmark,
header, HELLO sequence, SMSM init bits, crash handling), the sysctl names
(`kernel/panic.c`, `kernel/rcu/tree_stall.h`).

Guesswork: that H1 and H2 are chained (section 5); what the modem does with a
frame without pacmark; what `AT+CFUN?` does behind the AT interpreter; that the
watchdog registers of the timer block are at `+0x38` on the QSD8250; that the
ramoops RAM survives any reset; that netconsole works through the NCM gadget;
that panic reboots when the modem is dead (it should not).

Not known and worth finding out first (all in ladder steps 1 to 3): how long
after boot the earlier freezes happened; whether the SD card stalls with no
modem activity at all; whether any restart command works at all when the modem
is silent.

## 10. Results on the phone (31 Dec, image 12, kernel 7.1.6)

Steps 1, 3, 5, 6, 7 passed with no alarm (idle 5 min, `--smem --speed`, ten
read-only AT queries, RPC HELLO and server list, `--dry-frame`). DAL attach on
the modem side (ADIE, ACDB) and on the audio DSP (`DAL_AQ_AUD`) answered
status 0 with no alarm.

**Step 8 (`AT+CFUN?` alone, own boot, 123 s after boot, 60+ s of clean
heartbeat before) reproduced the freeze.** What the record shows, in order:

1. +0 s: marker, then the query. No answer ever reached the terminal.
2. +3 s: `msm proc_comm: modem did not answer (modem not ready) after 2000 ms:
   app cmd=0 status=3, modem cmd=0 status=0. Giving up; new calls fail for 10 s`
   and `qsd8250-pcom-clk: Failed to enable clock ID 16`. Clock 16 is one of the
   two SD card clocks (16 and 67, the runtime-PM cycle of patch 0073). The
   modem's proc_comm word, which read `00000001` all along, reads `00000000`
   from then on.
3. From then on: heartbeat `late=0ms` (the kernel is alive, ping answers),
   `io` 98 %, `psi_io full` 97 to 98 %, `blk=` (tasks in D state) climbing
   1, 10, 13, 19, 23, 31 and not recovering after 2 minutes. sshd gives no
   banner (it needs the disk). The PC watcher shows `BANNER NO` while `PING`
   answers.

So H4 is true (`AT+CFUN?` makes the modem stop serving proc_comm) and H1
and H2 are chained exactly as guessed: the root file system is on the SD card,
the card's clock is switched by a proc_comm call at each runtime-PM resume,
and that call is never answered. This is also the most likely cause of the
sporadic `mmc1: error -110`. It is the same signature as the two freezes of
29 Dec.

Fix to try (not yet done): keep the SD host and its two clocks on for good, so
no proc_comm call is needed while the card is in use, for example
`echo on > /sys/bus/amba/devices/a0400000.mmc/power/control` at boot, or in
the kernel `pm_runtime_forbid` / a clock left enabled in the host probe. Then
repeat step 8 on its own boot: if the heartbeat stays clean and only the AT
answer is missing, the chain is cut.

**With the SD host kept on (`power/control=on`, set by hand 15 s after boot),
the same step 8 no longer freezes the phone**: `AT+CFUN?` still gets no answer
and the modem still stops serving proc_comm (`mdm[... 00000000]`, flag
`MODEM-RESET!`, SMSM word 0x08010029 to 0x08010069), but the heartbeat stays
clean, `blk=0`, `psi_io` under 1 %, ssh keeps working. Fix shipped as
`pkg/91-htc-leo-sd-on.rules` (pkgrel 12).

**A plain `reboot` does not finish once the modem is silent.** It was run on
that boot 10 minutes after the query: the network went away at once, the phone
never came back (6 minutes waited, USB gadget gone from the network, no ping),
a hard reset (power key) was needed. So the restart path also goes through the
modem (proc_comm). Consequence for the tests: after any step that silences the
modem, do not `reboot`; ask for the power-key reset, and never run such a step
without the user being near.

Log of this run: not kept in git (it holds nothing secret, but it is 4 MB of
heartbeats); the lines above are the whole story.
