# HTC HD2: calls, SMS and mobile data (design note, tools, measurements)

Status (23 Dec 2026, branch `agent/modem2`): **the modem answers AT commands
from user space; nothing is in the image or the kernel yet.** What was
*measured on the phone* is marked "measured". What comes from other people's
kernels or from reading code is marked "believed".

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
| C. A tty ModemManager can see | small kernel driver `htcleo-smd-tty` (below) | 2 to 4 days incl. tests (module loop, no new image needed to try) | A validated first |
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

**C: the tty driver (design, nothing written to the tree yet).** A module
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

**What the user must provide:** one hard reset of the phone before the next
test; later a mini-SIM (PIN known or disabled), a second phone to call and
text it, for SMS sending a number he accepts to text (may cost money), the
operator's APN for data. Emergency numbers are not part of any test.
