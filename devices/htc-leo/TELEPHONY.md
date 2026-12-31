# HTC HD2: calls, SMS and mobile data (design note, tools, measurements)

Status (30 Dec 2026): **the modem answers AT commands from user space and from
the kernel module `htcleo_smd_tty`.** Since image 12 the module (patches 0090 to
0092) is in the image but blacklisted: it is loaded by hand, on purpose (section
12 has the results: read-only queries, no SIM). There are no calls, SMS or data
yet, and ModemManager is not allowed to use the port. Two freezes of the whole
phone happened (after `AT+CFUN?`, and after an RPC call, see
[AUDIO.md](AUDIO.md)); the cause is unknown. What was *measured on the phone*
is marked "measured". What comes from other people's kernels or from reading
code is marked "believed". The text below the "Short version" was written
before image 12: sections 8 to 11 describe the plan, section 12 what happened.

Short version of this round:

- The modem's AT channel (`DS`) works from user space, **but a channel must
  never be closed**: measured, after the Linux side closes it the modem goes
  `CLOSING` and stays there (at least 2 minutes). The first `smdat` closed the
  channel after every run and the next run wrote `OPENING` into that
  `CLOSING` modem; that is the most probable cause of the freeze (section 3).
- The tools were rewritten around "open once per boot, then only attach"
  (`smdat`, new `smdd`), tested against a fake modem that checks every field
  Linux writes (`tools/test.sh`).
- ModemManager cannot use a pty: it needs a real `tty` device with a udev
  event, so a small kernel driver is the way to ModemManager (section 6).
- The kernel waits for the modem for ever in `proc_comm` with interrupts off:
  one dead modem freezes the whole phone. Patch 0090 (not in the image) bounds
  that wait to 2 s.
- 29 Dec: the tty driver for ModemManager is written (`kernel/pending/0091`,
  `0092`), built as a module with gcc 15 and `W=1` without a warning, and its
  open/attach/never-close logic is tested on a PC against the fake modem
  (`tools/smdtty-test.sh`). **ModemManager must not be given the port yet:** it
  sends dozens of AT commands by itself, radio ones included (section 9). The
  first live tests go through a read-only filter (`tools/smdtty-filter`), plan in
  section 10.

## 1. How the phone talks to its radio

The QSD8250 has two CPUs: the ARM11/Scorpion running Linux ("apps") and an
ARM9 running the Qualcomm/HTC radio firmware ("modem", AMSS). They share RAM:

| Piece | What | Where |
|---|---|---|
| proc_comm | tiny command mailbox (clocks, GPIO, power). **Already used** by our kernel | first 64 bytes of SMEM |
| SMEM | 1 MiB of shared RAM, a heap of numbered items | physical `0x00100000` (`smem_mem` in the DTS) |
| SMD | "shared memory driver": ring buffers (FIFOs) named channels live in SMEM | items 13 (table), 14.. (channel state), 338.. (FIFOs) |
| SMSM | one 32 bit state word per processor ("init", "run", "reset") | SMEM item 85 |
| doorbells | apps -> modem interrupt: write 1 to `0xac100400 + 4 * n` (n = 0 SMD, 5 SMSM, 6 proc_comm). modem -> apps: VIC interrupts 0 (SMD) and 5 (SMSM) | CSR block `0xac100000` |

Phone functions are plain channels (names as the modem registers them):

| Channel | Use (believed, from the HTC 2.6.32/3.0 kernels and akprof2000's notes) |
|---|---|
| `DS` (cid 0) | **AT commands** (stream). `/dev/smd0` on the old kernels. Calls, SMS, SIM, network, signal |
| `RPCCALL` (2) | ONC-RPC router: audio, PMIC, charger, battery, time. Needed by the other topics (sound, charging) |
| `CONTROL` (5) + `DATA5/6/7` | mobile data: QMI-like control plus raw IP ("rmnet") |
| `DATA1/2/3/9`, `DIAG`, `GPSNMEA` | secondary AT ports, diagnostics, GPS NMEA |
| `DAL*`, `CS_*` | audio/video DSP internals |

Voice audio does **not** go through these channels: the call audio is routed
inside the SoC by the modem and the audio DSP; Linux only has to tell them
(by RPC) which route to use. That part belongs to the audio topic.

A channel is two "half channels" of 20 bytes, one per CPU:
`{ state, flags (DSR CTS CD RI HEAD TAIL STATE BLOCKREADINTR), tail, head }`.
The owner of a half writes its `state`, `flags` and `head`; the *other* CPU
writes that half's `tail`. So Linux may write: `apps.state`, `apps.flags`,
`apps.head` and `modem.tail`; never `modem.state/flags/head`. States: 0 CLOSED,
1 OPENING, 2 OPENED, 3 FLUSHING, 4 CLOSING, 5 RESET, 6 RESET_OPENING.

## 2. Measured on the phone (kernel 7.1.6, December 2026)

From `smemdump`, `smdat --watch` (read only) and `smdat` (writes):

- SMEM is initialised by the modem: heap `initialized=1`, 1 MiB exactly, SBL
  version word `0x000b0000`, build id `8650B--SDCAOPZM`, 23 channels. The layout
  is the "N-way" one: FIFO items from 338, SMSM word 0 = apps, 1 = modem.
- At boot, for every apps<->modem channel (`DS`, `DIAG`, `RPCCALL`, `CONTROL`,
  `DATA1/2/3/5/6/7/9`, `GPSNMEA`) the modem half is `OPENING` and the Linux
  half `CLOSED`: **a free channel is apps CLOSED / modem OPENING.** DS has 8 KiB
  FIFOs each way. SMSM: apps word 0 (nobody set INIT/RUN), modem word
  `INIT SMDINIT RPCINIT OEMSBL_RELEASE MODEM_CONTINUE` (`0x08010029`). The
  AT channel works with the apps SMSM word left at 0 (`--smsm` not needed).
- Open handshake: apps writes `OPENING` (and rings the doorbell), the modem
  answers `OPENED` in under a millisecond (first poll after the write already
  shows it), apps writes `OPENED`. At once the modem sends the banner
  `AT-Command Interpreter ready\r\n` (30 bytes).
- Answers are in **numeric form** (V0): `AT` -> `0\r`, `ATI` -> `Manufacturer:
  HTC`, `Model: HTC`, `Revision: HTC`, `IMEI: <15 digits, private>`,
  `+GCAP: +CGSM,+DS,+ES`, `0\r`. There is no `OK`. The old `smdat` waited for
  `OK`/`ERROR` and always ran into its timeout; the new one also recognises a
  line that is just `0`, `3`, `4`, `7`, `8`. (If a client needs text results
  it must send `ATV1` first; not tried.)
- **Close:** apps `CLOSED` + doorbell: the modem goes `CLOSING` within 2 ms
  and **stays there** (watched for 14 s in the same run, then again 2 minutes
  later: unchanged; proc_comm slots stay READY, the phone stays up). No other
  field moves. Nobody knows the way back to `OPENING` (the old kernels never
  closed DS: `rild` held it open for the whole uptime).
- proc_comm answers throughout (our clocks use it), so the ARM9 keeps running
  while the channel is `CLOSING`.
- No `/dev/smd*`, no remoteproc/rpmsg, no `qcom,smem` node: no driver looks at
  any of this. `ModemManager 1.25.95` (plugins built in, no plugin directory)
  and `qmi-utils` are installed, `mmcli -L` says "No modems were found".
- Environment note: on this boot the SD card rootfs went read-only at 271 s
  (`mmc1: tried to HW reset card, got error -110`, journal aborted): unrelated
  to the modem (before any of our runs) but it means `/tmp` is not writable;
  the tools were run from `/run`.

Not verified: any query other than `AT` and `ATI`, anything with a SIM, radio
state (`+CFUN`), data, voice, whether text mode (`ATV1`) works.

Previous art (believed): akprof2000 ran this same modem from a 3.0 kernel
(booted from Windows Mobile with HaRET) with `phoned`, a daemon owning
`/dev/smd0`: `ATI` answered "HTC HD2 T8585", registration, calls with voice,
SMS in text mode, all worked (`work/ref/akprof_status.md` in the porting
workspace). Useful: send `AT+CFUN=1` first (the radio may start off) and wait
about 6 s; with V.250 any byte sent while a call is being set up aborts it,
so do not poll `AT+CLCC` right after `ATD`/`ATA`; with weak 3G a manual
`AT+COPS=1,2,"<mccmnc>",0` (2G) worked better.

## 3. The freeze: analysis

What happened: `smdat AT ATI` worked ("closed: apps=0 modem=2"); a later run
with seven queries was followed by a dead phone (ssh and ping dead, USB gadget
still enumerated, no pstore); the user's reset brought it back.

**Mechanism by which a modem-side fault freezes Linux (read in the code, not
guessed).** `drivers/mfd/msm-proc_comm.c` waits for the modem in
`proc_comm_wait_for()` with `spin_lock_irqsave` held, `udelay(5)` in a
`while (1)` and no limit (the crash check was commented out). Every clock
enable/disable of every driver (SD card runtime PM, I2C, USB...) goes through
it. If the modem stops answering proc_comm, the next clock call spins for ever
with interrupts off: no timer, no USB, no network, nothing logged, and the USB
controller keeps its pull-up so the PC still sees the device. That looks
exactly like the incident. So whatever the trigger was, it must have made the
modem stop servicing proc_comm (an AMSS `ERR_FATAL`, which on HTC builds
resets the chip after a few seconds, would also explain "came back").

**Most probable trigger (inferred, not proven).** The first `smdat` ended every
run with apps `CLOSED`; measured above, that leaves the modem in `CLOSING`
for good. Its next run only checked that the *apps* half was CLOSED, wrote
apps `OPENING` into a modem that was `CLOSING`, and kept it so for 5 s (it was
waiting for `OPENED`), then wrote `CLOSED` again. An `OPENING` request to a
channel the modem considers closing is not a transition the protocol has (the
fake modem flags it as a violation), and firmware that asserts on unexpected
SMD states is common. Reproduced against the fake modem: old `smdat`, run
twice with one second between, writes exactly that
(`VIOLATION: apps went OPENING while the modem half was 4`).

Other findings in the old tool, all fixed:

1. On close it wrote `modem.head = 0` (`c.rcv->head = 0`): a field the modem
   owns. The fake modem flags it (`modem.head changed by someone else`). It
   cut the modem's idea of its own unread output behind its back.
2. It never waited for the modem's reaction to its close, so it could not know
   the state it left behind; a next run started blind.
3. Its open path accepted whatever the modem state was (no precondition on the
   modem half) and, if the modem half was already `OPENED`, went `OPENED`
   without any handshake.
4. Seven queries in one run: if one of them is the trigger there is no way to
   tell which. (`smdat` now takes one command per run unless `--multi`.)

Ruled out by reading the code: the doorbell/IRQ (the VIC enables nothing at
init, every interrupt line is masked, `/proc/interrupts` shows no spurious
count); mapping aliasing (SMEM is reserved memory, accessed by the kernel
through `ioremap`, by us through `/dev/mem` O_SYNC, same device type); polling
rate (one 20-word read per 2 ms).

Not excluded: a particular AT command crashing the modem (`AT+CPIN?`,
`AT+COPS?`, `AT+CGATT?` on a radio that was never switched on are the
suspects). The new protocol cannot tell; the one-command-per-run rule and the
procedure in section 5 can.

## 4. The tools (`devices/htc-leo/tools/`)

Static ARM binaries, `./build.sh OUTDIR` (podman, Debian trixie). No vendor
files. Everything works on a PC against `fakemodem`: `./test.sh` (needs gcc and
python3, about 35 s; 18 checks: open once and attach twice, refusals, a stale
channel, a modem that never answers, `--close`, a lock, a modem crash during a
session, `smdd` through a pty with the policy and a restart).

- `smdchan.h`: the channel code both tools share. Rules: write only your own
  fields; open only a free channel (modem `OPENING`); attach to a channel that
  is `OPENED` on both sides; refuse everything else without writing; one
  program at a time (`flock` on `/run/smd-ds.lock`); do not touch the SMSM
  words unless `smdat --smsm`.
- `smdat`: one shot. Read-only commands only (`atfilter.h`), **one command per
  run** (`--multi` to lift), never `ATD`, `AT@`, `AT$`, `AT+HTC*`, `;`. Ends by
  **detaching**: the channel stays `OPENED`, nothing is written; `--close`
  closes it (measured: unusable until reboot). `--dry-run` writes nothing;
  `--watch S` is read-only and prints every change of the channel halves,
  SMSM words and proc_comm slots with a millisecond clock. `-v` prints the
  state timeline.
- `smdd`: daemon, `smdd --link /run/smd/DS &`. Opens or attaches once, bridges
  the channel to a pty, polls (2 ms for 300 ms after traffic, else 20 ms),
  filters client lines through the same policy (refused lines get `ERROR` and
  are not sent; `--raw` allows everything but the never-list), detaches on
  SIGTERM, exits 3 and writes nothing if the modem leaves `OPENED`. Use from
  a shell: `timeout 3 cat /run/smd/DS & printf 'AT+CGMR\r' > /run/smd/DS`.
  While nothing reads, the modem's output piles up in the 8 KiB FIFO, so on a
  real system `smdd` is meant to run for the whole uptime.
- `smemdump`: unchanged, read only.
- `smdtty-filter` (29 Dec): the same read-only policy as `smdd`, in front of
  `/dev/ttyHTCLEO0` (a pty that filters line by line); the way to talk to the
  modem through the kernel driver until ModemManager is trusted (sections 8, 10).
  `smdtty-harness.c` + `smdtty-test.sh`: the protocol code of the kernel module
  compiled for the PC against `fakemodem` (section 8).
- `fakemodem` + `test.sh` + `ptyclient.py`: the test bench. `fakemodem` plays
  the modem as measured (OPENING -> OPENED on request, CLOSING and stuck after
  a close; `--returns` for the optimistic variant) and is a referee: it keeps
  the fields the modem owns and prints `VIOLATION` when Linux changes one or
  takes an illegal step. A crash (`--reset-after`), a stale channel
  (`--stale`) and a mute modem (`--no-answer`) can be simulated.

## 5. What was done on the phone, and the plan for the next boot

Done on 23 Dec (new binaries, nothing else touched; checked `uname`/`uptime`
after every step, the phone never stopped answering):

1. `smemdump --peek`: clean boot state (all channels apps CLOSED / modem OPENING).
2. `smdat --dry-run`, `smdat --watch 2`: read only.
3. `smdat -v --timeout 8 ATI` with a second `smdat --watch 14` running next to
   it: opened, banner, `ATI` answered, close; modem `CLOSING`, stuck (section 2).
   That used up this boot's DS channel (it cannot be reopened: the tools now
   refuse, writing nothing). So **no other AT query was sent**.

To go further the user has to reboot the phone (hold power), then, in this
order, stopping at the first sign of trouble:

1. `smemdump` : DS must be apps CLOSED / modem OPENING again.
2. `smdd -v --link /run/smd/DS 2>/run/smd.log &` (as root, from `/run`, the
   rootfs may be read-only). Check the phone answers.
3. One query at a time through the pty, checking the phone after each, in this
   order: `AT+CGMI`, `AT+CGMM`, `AT+CGMR`, `AT+CSQ`, `AT+CFUN?`, `AT+CREG?`,
   `AT+CPIN?`, `AT+COPS?`. If the phone dies: the culprit is the last query;
   stop, do not retry. If `/run/smd.log` or `dmesg` show `msm proc_comm: modem
   did not answer` the freeze is confirmed as a modem hang (needs patch 0090).
4. Leave `smdd` running for the SIM tests (never stop it unless needed: that
   is fine, it detaches and a new one attaches).

With a SIM (mini-SIM, under the battery, phone off to change it, PIN known or
disabled): `AT+CFUN=1` (needs `--raw`, a conscious step), wait 6-10 s, then
`AT+CPIN?`, `AT+CREG?`, `AT+COPS?`, `AT+CSQ`. Incoming call: `AT+CLIP=1`,
`AT+CRC=1`, call the HD2, watch `+CRING`/`+CLIP` (no sound: audio is another
topic). SMS in text mode (`AT+CMGF=1`, `AT+CMGL="ALL"`, sending needs the Ctrl-Z
framing, not in `smdd`'s policy). Emergency numbers are never tested and
`smdd` refuses `ATD` in every mode.

## 6. Road to a usable phone (honest estimates)

| Step | What | Estimate | Needs |
|---|---|---|---|
| A. AT from user space | `smdd` + a script or `picocom`: SIM state, signal, registration, SMS, incoming call text | **done in code**, tested only against the fake modem and for `ATI` on the phone; one reboot + the procedure of section 5 to validate | user: reboot once; later a SIM |
| B. Bound the proc_comm wait | patch 0090 (below) | written, applies on pristine, compiles; not run on hardware | a new image |
| C. A tty ModemManager can see | kernel module `htcleo-smd-tty` (section 8) | **written and compiled, PC-tested; one reboot and the plan of section 10 to validate** (a `.ko` can be tried with `no_dt=1`, no new image) | A validated first |
| D. ModemManager calls/SMS/SIM/signal | udev rules (physdev UID, `ID_MM_PORT_TYPE_AT_PRIMARY`), generic plugin, HTC dialect (`@HTCCSQ` unsolicited lines, numeric results: `ATV1` at probe) | about a week | C, a SIM, a second phone |
| E. Voice audio | route + volume + mute by ONC RPC (`RPCCALL`), audio DSP, speaker/earpiece; Linux RPC router shared with the sound topic | weeks | sound topic; no sound tests until the user agrees |
| F. Mobile data | `CONTROL` + `DATA5` (QMI-like "CE AMSS" in the HD2 kernels) + a net device | weeks | SIM with data, APN |

**Why not ModemManager on the pty.** MM sees ports through udev events of the
`tty`, `net`, `usbmisc`, `wwan` or `rpmsg` subsystems (`80-mm-candidate.rules`
read on the phone). A pty slave has no uevent, so MM never learns of it; there
is no MM plugin that takes a path. A port also needs a device parent or an
`ID_MM_PHYSDEV_UID` set by a rule (the installed `77-mm-qcom-soc.rules` does
that only for rpmsg ports of the `qcom-q6v5-mss` driver, not for us). The
generic plugin is built in (`mm_builtin_plugins_load`), so once a real tty
exists a rule such as `SUBSYSTEM=="tty", KERNEL=="ttyHD2*",
ENV{ID_MM_PHYSDEV_UID}="htc-leo", ENV{ID_MM_PORT_TYPE_AT_PRIMARY}="1"` is the
whole configuration (believed from the MM source layout; untested). Plain AT
tools (`picocom`, `chat`, scripts) do work on the pty today.

**C: the tty driver (the design as it was before writing it; what was written
is in section 8).** A module
that does what `smdd` does, inside the kernel, and registers a `tty` device
under a platform device parent so udev tags it:
`ioremap` SMEM (`0x00100000`, already reserved) and the CSR page
(`0xac100000`), find `DS` in the table, **attach or open exactly like
`smdchan.h`** (never close: `tty->close` only detaches), a delayed work polls
every 10 ms (HZ is 100) with a bounded `fifo -> tty_insert_flip_string` and
`write -> fifo + doorbell 0`, `modem state != OPENED` -> hang up the tty and
stop writing. About 300 lines. Why not mainline `qcom_smd` (rpmsg):
(1) `qcom_smem` needs a hardware spinlock (`hwlocks`, the 8x50 has none),
(2) `qcom_smd` creates only *packet* channels, `DS` is a *stream* (`ctype
0x100`), (3) the modem's interrupt is VIC hw irq 0, and the VIC driver
(`irq_domain_create_legacy(..., first_irq 0)`) maps it to Linux irq 0, which
the DT code treats as "no interrupt" (the DTS even lists hw irq 0 as a
"fake wakeup" in `irq-mapping`): polling avoids it; interrupts later need
a domain offset, (4) the doorbell would be a `syscon` write
(`qcom,ipc = <&csr 0x400 0>`), (5) the SMSM apps bits are not handled by the
mainline `smsm.c` (other layout; the AT channel did not need them). The
rpmsg route also gives `RPCCALL`/`DAL` for the audio topic through the same
transport, but only after (1) to (5): weeks, not days, and the protocol
rules above (never close, attach) would have to be forced into code written
for the opposite assumption. Recommendation: the small tty driver first;
revisit rpmsg when audio needs `RPCCALL` and `DAL` from the kernel.

**B: patch `kernel/0090-mfd-msm-proc_comm-give-up-after-2s.patch`.** Bounds
the two waits to 2 s, prints the four proc_comm words once, returns
`-ETIMEDOUT`, and fails the following calls at once for 10 s (clock
`ktime_get_ns()`: `jiffies` stand still with interrupts off). Checked: `git
apply --check` on the pristine tree, applies on the patched tree used for module builds, compiles with
gcc 15 and `W=1` without a warning (object only: the phone was not rebooted).
It is deliberately **not** in the `APKBUILD`; to enable it add the file to
`source=` and its sha512 to `sha512sums=`. Risk: a real command slower than 2 s
would now fail (none is known; the SD card and I2C clocks take microseconds).
Benefit: a modem fault becomes an error message in `dmesg` instead of a dead
phone, so a future incident leaves evidence.

**E: voice, only noted.** The call audio path is inside the modem/Q6; Linux
selects routes and gains through ONC RPC (`RPCCALL`, programs for audio and
PMIC speaker/mic blocks) and the headset/earpiece amplifiers; nothing in this
note touches sound and no sound test should be run without the user. See
`AUDIO.md` of the audio topic.

## 7. What is still unknown

- The way back to `OPENING` after a close (if there is one): maybe a modem
  reset, maybe the second doorbell kind, maybe never. Not needed if nobody
  closes; do not experiment on the live phone.
- Which of the earlier seven queries, if any, crashes the modem (section 5).
- Whether the modem needs the apps SMSM `RUN` bit before it registers on a
  network or handles calls (the AT channel did not).
- Text results (`ATV1`) and whether `ATE0`/`ATZ` are tolerated.
- Everything with a SIM.
- Interrupt delivery from the modem (VIC irq 0 / 5) is untested; polling is
  enough for AT.
- More in section 11 (tty driver, ModemManager).

**What the user must provide:** one hard reset of the phone before the next
test; later a mini-SIM (PIN known or disabled), a second phone to call and
text it, for SMS sending a number he accepts to text (may cost money), the
operator's APN for data. Emergency numbers are not part of any test.

## 8. The kernel tty driver `htcleo-smd-tty` (written 29 Dec, not run on the phone)

Files (all under `devices/htc-leo/kernel/pending/`, **not** in the APKBUILD, not
in the image, no pkgrel bump; the lead decides):

| File | What |
|---|---|
| `0091-tty-add-the-htcleo-smd-tty-modem-at-channel-driver.patch` | `drivers/tty/htcleo-smd-tty.c` (the tty and the polling), `drivers/tty/htcleo-smd-core.h` (the SMD protocol, no kernel API), Kconfig `HTCLEO_SMD_TTY` (tristate), Makefile |
| `0092-dts-htc-leo-smd-tty-node.patch` | node `smd-tty@ac100400` in `qcom-qsd8250-htc-leo.dts` |
| `config-additions.smd-tty` | `CONFIG_HTCLEO_SMD_TTY=m`, to append to `config-additions` and `config-htc-leo.armv7` when the patches go in |

Both patches were generated against the tree of image 9 (the pristine tree
`work/clean7`, which already has the older patches, plus 0010 0011 0012 0061
0062 0074) and `git apply --check` passes on it, in this order, after 0090 or
without it (0090 touches `drivers/mfd` only). They are meant to be the last
two patches of the list.

**What it does.**

- Probe (module load or device bind): maps SMEM (1 MiB at `0x00100000`, from
  the `memory-region` of the node, like the charger driver) and the SMD
  doorbell word `0xac100400`, **reads** the channel table, logs the two halves
  of `DS`, registers `/dev/ttyHTCLEO0` (parent = the platform device, so udev
  gets a real `tty` event). It writes nothing to the channel.
- First `open()` of the tty (or `autoconnect=1` at load): the same rules as
  `smdchan.h`:

  | apps half | modem half | what the driver does |
  |---|---|---|
  | CLOSED | OPENING (stable 20 ms) | open: apps OPENING, wait for modem OPENED (5 s), apps OPENED |
  | OPENED | OPENED | attach, write nothing |
  | OPENING, written by this very module | any, answers OPENED late | finish the handshake (apps OPENED) |
  | anything else | anything else | **refuse: log and `-EIO`, nothing written** |

  The pointers of the FIFOs must be inside the FIFO or the channel is refused.
- **Never closes.** `close()` of the tty, hangup, `rmmod`, reboot and poweroff
  (`.shutdown` is empty on purpose) do not write the channel. After `rmmod` the
  channel stays OPENED and the next `insmod` attaches.
- One difference from the user-space tools: when the modem does not answer our
  OPENING in time, `smdchan.h` wrote CLOSED back; the module leaves OPENING
  alone (CLOSED is a close) and finishes the handshake at the next open if
  the modem answered late. (Not measured on the real modem, which has always
  answered in under a millisecond.)
- Polling: one ordered, freezable workqueue with a delayed work. Every
  `poll_ms` (10 ms, 1 jiffy at HZ=100) while the tty is open or data moved in
  the last 300 ms; inside a burst up to ten passes 1 to 2 ms apart; every
  `closed_poll_ms` (200 ms) when nobody has the tty open. Each pass first
  checks the channel (`smdc_check`: modem OPENED, apps OPENED, pointers sane);
  if not: **lost**, one error in the log, the tty is hung up, the transmit queue
  is dropped, nothing more is written, every later open returns `-EIO` until
  the module is loaded again (then it attaches if both halves are OPENED).
- The tty has a 2 KiB transmit queue (the work moves it into the 8 KiB FIFO
  of the modem, so only one context ever touches the shared memory), a raw
  line (no echo, 115200 8N1 is cosmetic), `tiocmget` says carrier/DSR/CTS when
  connected, `closing_wait` 1 s.
- Received bytes: while the tty is open they go to the tty and only what the
  tty accepted is consumed from the modem FIFO. While it is closed: before it
  was ever opened and closed they stay in the modem's 8 KiB FIFO (so the first
  user sees the banner `AT-Command Interpreter ready`); after the first close
  they are read and thrown away (`drain_closed=Y`, counted in `dropped`) so
  that unsolicited reports cannot fill the FIFO and block the modem
  (not known what the modem does when it is full).
- **Nothing is filtered.** Whatever user space writes goes to the modem. That
  includes `AT+CFUN=1`, `AT+COPS=...`, `ATD...`, and the `AT@`/`AT$`/`AT+HTC`
  vendor commands. See section 9.
- Does not take `/run/smd-ds.lock` (the user-space tools' lock): **never run
  `smdd` or `smdat` (they map `/dev/mem`) while the module is loaded**; the module and `smdd` would both write the
  apps half. `smdtty-filter` is fine (it goes through the tty).

**Module parameters** (`/sys/module/htcleo_smd_tty/parameters/`):

| Parameter | Default | Meaning |
|---|---|---|
| `poll_ms` | 10 | poll period while open or busy, 5..1000, changeable at run time |
| `closed_poll_ms` | 200 | poll period while nobody has the tty, 5..1000, run time |
| `drain_closed` | Y | after the tty has been opened and closed once, discard the modem's output while closed |
| `trace` | N | log the number of bytes moved by each pass (never their content: the modem output holds phone numbers and identities) |
| `connect_wait_ms` | 1000 | at the first open, how long to wait for the modem half to show OPENING |
| `open_wait_ms` | 5000 | how long the modem has to answer OPENED |
| `autoconnect` | N | open or attach at load instead of at the first tty open |
| `no_dt` | N | no device tree node: create the platform device at load (SMEM `0x00100000`, doorbell `0xac100400`). Lets a `.ko` be tried on the image-9 kernel without a new dtb. Ignored if the tree has the node |

**What to read.** `cat /sys/bus/platform/drivers/htcleo-smd-tty/*/status`
(reads shared memory, writes nothing, safe at any time):
`apps=OPENED modem=OPENED connected=1 lost=0 open=1 rx=.. tx=.. dropped=.. modem_fifo_pending=.. tx_queue=..`.
In `dmesg` (prefix `htcleo-smd-tty ...`):

| Message | Meaning |
|---|---|
| `channel DS found (cid 0, fifo 8192 bytes each way): apps=A modem=M; nothing is written until the tty is opened` | probe, read only. Expected on a fresh boot: `apps=CLOSED modem=OPENING` |
| `connecting: apps=A modem=M` then `channel DS opened` or `attached (it was already open)` | first open. Expected on a fresh boot: opened |
| `cannot use the channel: <why> (apps=A modem=M)` | refused, nothing written. **Stop and read the reason** |
| `<why>: apps=A modem=M. Nothing more is written to the channel; the tty is hung up ...` | channel lost (modem left OPENED, someone wrote our half, wild pointers) |
| `unloaded; the channel is left as it was (apps=A modem=M), nothing written` | `rmmod` |
| `msm proc_comm: modem did not answer ...` | patch 0090 (not in the image): the modem hung |

**What was tested.** (a) Compiles: gcc 15, `W=1`, the phone's config
(`work/chk6/phone.config`) + `CONFIG_HTCLEO_SMD_TTY=m`, armv7, no warning;
the whole tree's `make modules` and `modpost` pass with it; the stripped
module (27 KiB) is at `HTC_HD2/work/modem3/htcleo-smd-tty.ko` (the build
scripts and the tree are next to it: `build.sh`, `src/`, `out/`; recipe as in
`work/chk6/mod2.sh`). `vermagic` is `7.1.6 preempt mod_unload modversions
ARMv7 p2v8`, the same string as `work/chk6/htcleo-mdp3.ko`; `insmod` refuses it
if the phone's `uname -r` differs (check before trusting variant (b)). The
device tree builds, with `W=1` too and no warning on the new node. (b)
`tools/smdtty-test.sh` (needs gcc, awk, python3, about 25 s): compiles
`htcleo-smd-core.h` **extracted from the patch** (so it is the shipped code)
with `tools/smdtty-harness.c` against `fakemodem` and checks: open once then
attach, three connects change the modem state once; 3000 commands through the
8 KiB rings (wrap around), 100 % answered; stale channel, rogue close
(apps CLOSED / modem CLOSING) and wild pointer are refused with no write; a
mute modem leaves apps OPENING, never CLOSED; a late modem is finished at the
next connect; a modem crash is seen by `smdc_check` and nothing is written
after it; `smdtty-filter` in front of a fake tty lets read-only queries
through and answers ERROR to `AT+CFUN=1`, `ATD`, `AT+HTC*`. The fake modem
referees every write.
**Not tested:** the tty layer (open, close, hangup, flow of data through the
line discipline), the workqueue timing, the doorbell on real hardware, the
device tree node, suspend and resume, two openers at once, `rmmod` with the
channel open, and everything on the real modem.

## 9. ModemManager: what it will send (read before installing the udev rule)

The rule is in `pkg/udev/90-htc-leo-modem.rules.not-installed` (`ID_MM_PHYSDEV_UID`,
`ID_MM_PORT_TYPE_AT_PRIMARY`, baud and flow control hints). It is **not
installed by the package**, on purpose: the moment `/dev/ttyHTCLEO0` carries
those tags, ModemManager opens it and talks to the modem by itself.

**How this list was made.** There is no phone and no MM trace. It comes from
the strings of the ModemManager 1.24.2 binary on the PC (`/usr/sbin/ModemManager`;
the phone has 1.25.95, believed the same for these) and from knowing its
source layout. So: it is the set of commands MM *can* send; the order, the
retries and the conditions are not traced. Expect more than listed.

| Phase | Commands (believed) | Effect |
|---|---|---|
| Port probing (only when the port has no type tag; with `ID_MM_PORT_TYPE_AT_PRIMARY` MM is believed to skip it) | `AT` (several tries, `ID_MM_TTY_AT_PROBE_TRIES`), `ATI`/`ATI1`, `AT+GCAP`, `AT+CGMI`/`AT+GMI`, `AT+CGMM`/`AT+GMM` | read only |
| Port init sequence (every AT port it uses) | `ATE0`, `ATV1`, `AT+CMEE=1`, `ATX4`, `AT&C1`, `AT+CTZU=1`, probably `ATZ` first | **change the modem's session settings.** `ATV1` switches the answers from numeric (`0`) to text (`OK`): which is what MM needs (its parser does not know numeric answers: with the modem as it is, the first `AT` may just time out, see section 11). `ATZ` resets the AT profile (unknown here). `AT+CTZU=1` asks the modem to update its clock from the network |
| Identity | `AT+CGMR`/`+GMR`, `AT+CGSN`/`+GSN` (IMEI), `AT+CIMI` (IMSI), `AT+CNUM`?, `AT+CSCS?`/`=?`/`="..."`, `AT+CGSM`, `AT+WS46=?`, `AT+CGDCONT=?`/`?`, `AT+CLCK=?`, `AT+CMGF=?`, `AT+CPMS=?`, `AT+CNMI=?`, `AT+CSCB=?`, `AT+CUSD=?`, `AT+CLCC=?`, `AT+CEREG=?`, `AT+C5GREG=?`, `AT+IFC=?` | read only except `+CSCS="..."` (character set) |
| SIM | `AT+CPIN?`, `AT+CRSM=176,12258,0,0,10` (ICCID), `28486` (service provider name), `28589` (administrative data), `28599` (emergency numbers), `28478`/`28479` (group ids), `AT+CPIN="..."` (only if a PIN is given with `mmcli --pin`) | SIM *reads*; a wrong PIN costs a try |
| Power | `AT+CFUN?`, **`AT+CFUN=1`** | `+CFUN=1` turns the **radio on** if it is off |
| Network | `AT+COPS?`, `AT+COPS=3,0`, `AT+COPS=3,2` (output format), `AT+CREG=2`/`1`/`0`, `AT+CGREG=...`, `AT+CEREG=...`, `AT+CSQ`, `AT+CESQ`, `AT+CGATT?`, `AT+CGEREP=...`, **`AT+COPS=0`** and `AT+COPS=1,2,"mccmnc"` (automatic or manual registration, when asked to register), **`AT+COPS=?`** (a network scan, only if asked) | the settings change what the modem reports; `COPS=0` and `=?` use the radio |
| Data | `AT+CGDCONT=n,"IP","apn"` (writes a PDP context), `AT+CGACT=0`/`1`, `AT+CGATT=0`/`1`, `ATD*99#` | only with a connection request (NetworkManager) |
| Voice and SMS | `AT+CLIP=1`, `AT+CCWA=1`, `AT+CLCC` (also polled while a call exists), `AT+CHLD=n`, `ATA`, `ATH`/`AT+CHUP`, `ATD...;`, `AT+CMGF=0`/`1`, `AT+CNMI=2,1,2,...`, `AT+CPMS="..."`, `AT+CMGL=4`, `AT+CMGR`, `AT+CMGS`, `AT+CMSS`, `AT+CMGD`, `AT+CUSD=...` | settings at start; calls, sends and deletes only on a user action |

**Which ones are dangerous for this modem, and why.**

1. **The burst.** The phone froze once after a run of seven queries (cause not
   found, section 3). MM sends several dozen commands within seconds and
   cannot be told "one command, then check the phone". Whatever the trigger
   was, MM is the worst possible client for it. This is the main reason for
   the filter-first plan.
2. **`AT+CFUN=1`.** First radio emission of this phone with this kernel,
   unprepared. (akprof2000 sent it first on his 3.0 kernel and it worked, believed.)
3. **`AT+COPS=0` / `=?` / `AT+CGATT`.** Network search and attach: heavy work
   for the ARM9 while it also serves our `proc_comm`. Suspects of section 3.
4. **`ATZ`, `AT&C1`, `AT+CMEE`, `AT+CTZU`, `ATV1`.** Change the session; `ATV1`
   also changes the format every other client sees (`smdat` accepts both; the
   old numeric assumption of `smdd` users breaks).
5. **`AT+CPIN="..."`.** With a wrong PIN burns a try; MM only sends it when
   told. Do not give it a PIN until the SIM tests.
6. **Emergency numbers.** MM does not dial by itself; `ATD` goes only with
   `mmcli --voice-create-call`. Not part of any test.
7. **Identity in the logs.** `ModemManager --debug` prints IMEI, IMSI, ICCID and
   numbers. Never paste or commit those logs.

**There is no way to put the read-only filter in front of ModemManager**: a pty
has no udev event, and the driver deliberately does not filter. So the filter is
used for everything *before* MM, MM goes last, without a SIM first, with the
radio state read beforehand (if `AT+CFUN?` already says 1, MM's `+CFUN=1` is a
no-op), and the step is the last one of the plan (section 10, step 11).
Alternative if the lead wants a safety net in the kernel: a module parameter
`readonly=1` that refuses lines other than the `atfilter.h` ones. Not written:
the task said not to filter in the kernel; it is about 60 lines.

## 10. Test plan for the next boot (desk work only, nothing was run on the phone)

Rules for the whole plan: the user starts it; one change per step; after every
step check `uname -r; uptime`, `dmesg | tail` and the `status` file; **at the
first sign of trouble stop** (a refusal message, a lost channel, the phone
slow or silent). Stopping is always safe for the channel: `kill` the client,
`rmmod` (when nobody has the tty), or hold the power button, which resets the
modem too (the channel is free again at the next boot, measured). The
driver never closes the channel; nothing in this plan does.

**Decisions for the lead before the morning**

- How the module reaches the phone: (a) a new image with 0091 + 0092 + the
  config line (pending files, new APKBUILD sums, kernel rebuild ~37 min), or
  (b) the `.ko` built against the image-9 tree, loaded with `no_dt=1`
  (`modinfo` must show the phone's `vermagic`; GCC 15 build, see section 8). (b)
  needs no image.
- Strongly advised: include patch 0090 in whatever is built. Without it a
  modem hang freezes the phone silently with no log; with it the phone
  survives and says `modem did not answer`. The tty driver makes this more likely
  than before only by using the channel more.
- Build the tools: `tools/build.sh OUTDIR` now also builds `smdtty-filter`.

**Steps** (the phone is plugged in, reachable, fresh boot after a reset, nothing
else touched `DS` this boot: no `smdd`, no `smdat`)

0. PC: `tools/smdtty-test.sh` (must say `ALL OK`) and `tools/test.sh`.
   Copy to the phone's `/run` (the rootfs may be read-only): the `.ko` (or use
   the new image), `smdtty-filter`, `smemdump`. Open a second ssh session with
   `dmesg -w`.
1. Read only: `./smemdump --peek` (or the `smdat --dry-run`): `DS` must show
   `apps CLOSED / modem OPENING`. If the modem half is not OPENING, the
   phone was not reset since an earlier close: **reset it, do not go on.**
2. One change: **load the module**, without touching the channel:
   `insmod /run/htcleo-smd-tty.ko no_dt=1` (variant (a): `modprobe htcleo_smd_tty`).
   Expect in dmesg: `channel DS found (cid 0, fifo 8192 ...): apps=CLOSED modem=OPENING;
   nothing is written until the tty is opened`.
   `ls -l /dev/ttyHTCLEO0`; `cat /sys/bus/platform/drivers/htcleo-smd-tty/*/status`
   (`connected=0`); `udevadm info /dev/ttyHTCLEO0 | head -20` (a parent
   device, no ModemManager tags yet); `./smemdump --peek` again: unchanged.
   Anything else: `rmmod htcleo_smd_tty`, stop.
3. One change: **open the channel with a human behind the filter.**
   `/run/smdtty-filter --link /run/smd/DS 2>/run/filter.log &`. Expect dmesg
   `connecting: apps=CLOSED modem=OPENING`, `channel DS opened: apps=OPENED
   modem=OPENED, fifo 8192 bytes each way`; status `connected=1 open=1`.
   `timeout 2 cat /run/smd/DS` shows `AT-Command Interpreter ready`.
   Any `cannot use the channel` or `lost`: stop, copy dmesg.
4. `AT` sent as `printf 'AT\r' > /run/smd/DS` while `timeout 2 cat /run/smd/DS`
   reads: answer `0`. Then, one per step, checking the phone between:
   `ATI`, `AT+CGMI`, `AT+CGMM`, `AT+CGMR`, `AT+CSQ`, `AT+CFUN?`, `AT+CREG?`,
   `AT+CPIN?`, `AT+COPS?`, `AT+CGATT?` (the suspects of section 3 last). If
   the phone dies, the culprit is the last query and the tty driver is cleared
   (the same bytes went out in the user-space tests).
5. One change: **close and reopen the tty.** `kill` the filter; wait 5 s;
   `status` must still show `apps=OPENED modem=OPENED connected=1 open=0`;
   dmesg must show nothing new. Start the filter again: there must be no new
   `channel DS opened` line, and `AT` must answer.
6. One change: **unload and reload.** Kill the filter, `rmmod htcleo_smd_tty`
   (dmesg: `unloaded; the channel is left as it was (apps=OPENED modem=OPENED)`),
   `smemdump --peek` still OPENED/OPENED, `insmod` again (`found ... apps=OPENED
   modem=OPENED`), start the filter: `attached (it was already open)`, `AT`
   answers. This is the attach path, never closing, on the real modem.
7. Soak: filter running, nobody typing, 10 minutes: `status` counters, `top`
   (CPU of `kworker`), `/proc/interrupts` unchanged, battery voltage slope vs
   before. Expected: negligible. If the CPU use or battery is bad, raise
   `closed_poll_ms` and `poll_ms` (they can be written at run time).
8. Optional, on purpose: text results. `smdtty-filter --raw` (restart it),
   send `ATV1`, then `AT`: answers should become `OK`. Does the modem accept
   `ATE0`? (`ATE0` is what MM sends.) One command, one check. This changes only
   the session format. Do **not** send `ATZ` yet.
9. With a SIM (later, user decides): `AT+CPIN?`, `AT+CIMI` is private (do not
   record), `AT+CFUN?`; only then, deliberately, `AT+CFUN=1` through
   `--raw`, wait 6 to 10 s, `AT+CREG?`, `AT+COPS?`, `AT+CSQ`. As in section 5.
10. Compare the filter's refusals in `/run/filter.log` with section 9: every
    command MM may send that the filter refused is one that has not been tried
    by hand. Try each on its own (with the lead), starting by the ones that
    only set a mode (`AT+CMEE=1`, `ATX4`, `AT&C1`, `AT+CTZU=1`, `AT+CREG=2`,
    `AT+CNMI=2,1,2,0,0`).
11. **Last, only if 1 to 10 are good: ModemManager** (without a SIM first).
    `rc-service modemmanager stop` and kill the filter (one program on the tty);
    start `ModemManager --debug` by hand with the output to `/run/mm.log`
    (private data: never paste it); install the rule by hand (see the comment
    in `pkg/udev/90-htc-leo-modem.rules.not-installed`) and `udevadm trigger
    --action=add /dev/ttyHTCLEO0`; watch `dmesg -w` and `grep -E '(-->|<--)'
    /run/mm.log`. **Stop at the first doubtful line:** `kill` ModemManager,
    `rm` the rule, `udevadm control --reload`. Then `mmcli -L`.

## 11. Open questions (29 Dec)

- **Does ModemManager survive numeric answers?** The modem answers `0` to
  `AT` (V0). MM's AT parser expects `OK`. Its first `AT` may time out and it
  may never get to its own `ATV1`. Possible fixes: send `ATV1` by hand once per
  boot (step 8) before MM, or a udev-time one-shot. Check with the first MM test.
- Does the modem accept `ATZ`, `ATE0`, `ATV1`, `ATX4`, `AT&C1`, `AT+CMEE=1`,
  `AT+CTZU=1` and what do they change? Unknown, never sent.
- The exact AT sequence of ModemManager 1.25.95 on this modem: traced only from
  strings; a real trace needs a harmless target (e.g. a pty-backed fake modem
  with a udev-visible tty on the PC: not done).
- Is the first `AT` after the banner ever lost if the client writes before the
  banner is read? Not seen.
- What does the modem do when its output FIFO (8 KiB) is full? The driver avoids
  it (`drain_closed`), nothing measured.
- Suspend: the workqueue is freezable and the driver does nothing special; the
  SMSM apps word is not touched at all (the AT channel worked with it at 0), so
  whether the modem accepts the apps going to sleep without telling it is
  unknown. Do not suspend during the first tests.
- Interrupt instead of polling: needs the VIC offset fix of section 6; the
  cost of polling at 10 ms (100 wakeups/s) is not measured (step 7).
- Several openers (`filter` + MM, or two terminals): the tty layer allows it,
  the modem sees interleaved commands. Not handled, not tested.
- If the modem half ever leaves OPENED (crash, reset), the only way back is a
  phone reset (the driver stays "lost" until the module is loaded again, and
  then it will refuse a CLOSING/RESET modem). Same as `smdd`.
- SMS sending needs Ctrl-Z framing and `>` prompts; the driver is a plain byte
  pipe so it works, but the filter policies do not know it.
- Audio (section 6 E) and data (F) are untouched.

## 12. Test results on the phone (image 12, 29 Dec 2026)

Tested by hand with `htcleo_smd_tty` and `smdtty-filter`, read-only queries only, one at a time:

- Channel `DS` opens cleanly (apps and modem both OPENED); closing the tty and opening it again does not reopen the channel; unloading and loading the module leaves it open and the driver says "attached (it was already open)".
- Answers: `AT`, `ATI`, `AT+CGMI`, `AT+CGMM`, `AT+CGMR`, `AT+CSQ` (99,99), `AT+CREG?` (0,0), `AT+CPIN?` (SIM not inserted), `AT+COPS?` (2), `AT+CGATT?` (0). No SIM was present.
- A few minutes with the channel open: no CPU use, no extra interrupts.
- **Warning:** on the first run, the phone froze (ping answered, sshd did not) right after `AT+CFUN?`. It did not repeat on the second boot, where `AT+CFUN?` was not sent. Do not send `AT+CFUN?` until it is understood.
  The analysis of the three freezes and a safe test protocol are in `FREEZE.md`; the AT filter now holds `AT+CFUN...` back.
