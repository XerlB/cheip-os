# HTC HD2: calls, SMS and mobile data (design note and first tests)

Status: **research and two small tools. Nothing here is in the image or the
kernel yet.** What was *read on the phone* is marked "verified". What comes
from other people's kernels or from reading code is marked "believed".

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

## 2. Verified on the phone (kernel 7.1.6, December 2026)

`smemdump` (below, read only) gives, on the running image:

- SMEM is initialised by the modem: heap `initialized=1`, 1 MiB exactly
  (`free_offset + available = 0x100000`), SBL version word `0x000b0000`
  (= 11, the "heap" layout that mainline `qcom_smem` knows).
- The modem firmware is **running and in a clean state**: build id
  `8650B--SDCAOPZM`, 23 channels in the table. For every apps<->modem channel
  (`DS`, `DIAG`, `RPCCALL`, `CONTROL`, `DATA1/2/3/5/6/7/9`, `GPSNMEA`) the
  modem half is `OPENING` and the Linux half is `CLOSED`: the modem is
  waiting for Linux to open them. Nobody has (the kernel has no SMD driver).
  This is the better case: akprof2000's HaRET boot found channels that
  Windows Mobile had left half open, and had to patch around that.
- The layout is the "N-way" one (`CONFIG_MSM_N_WAY_SMD` in the 2.6.32 HD2
  kernel): FIFO items start at 338 (not 138), SMSM word 0 = apps, 1 = modem.
  `DS` has 8 KiB FIFOs each way, `DATA5..7` 32 KiB.
- SMSM: apps word is `0` (no `INIT/RUN` set), modem word is
  `INIT SMDINIT RPCINIT OEMSBL_RELEASE MODEM_CONTINUE`. Android's `smd_core_init()`
  sets `INIT|SMDINIT|RPCINIT|RUN` on the apps word before using the channels.
  Whether the modem answers AT before that is **not known**; `smdat --smsm`
  does it.
- proc_comm works (our clocks use it), so the ARM9 handles requests.
- No `/dev/smd*`, no remoteproc/rpmsg class, no `qcom,smem` node: no driver
  looks at any of this today. ModemManager, `mmcli` and `qmi-utils` are
  installed in the image; no modem exists for them yet.

Not verified: that the AT channel answers, anything with a SIM, the radio
state (`+CFUN`), data, voice.

Previous art (believed): akprof2000 ran this same modem from a 3.0 kernel
(booted from Windows Mobile with HaRET) with `phoned`, a daemon owning
`/dev/smd0`: `ATI` answered "HTC HD2 T8585", registration, incoming and
outgoing calls with voice, SMS in text mode, all worked
(`work/ref/akprof_status.md` in the porting workspace). Useful facts from
there: send `AT+CFUN=1` first (the modem may start with the radio off) and
wait about 6 s; `V.250`: any byte sent while a call is being set up aborts it,
so do not poll `AT+CLCC` right after `ATD`/`ATA`; with weak 3G a manual
`AT+COPS=1,2,"<mccmnc>",0` (2G) worked better.

## 3. The two tools (`devices/htc-leo/tools/`)

Static ARM binaries; build in a container: `./build.sh OUTDIR` (podman,
Debian trixie, `arm-linux-gnueabihf-gcc`). No vendor files, nothing copied
from the phone's firmware.

- `smemdump`: **read only**. Maps SMEM with `PROT_READ`, prints items, SMSM
  words, the channel table and both halves of each channel. `--peek` shows
  bytes waiting in the FIFOs without consuming them, `--save f` keeps the raw
  MiB (it contains the IMEI: do not publish it), `--file f` parses a saved
  copy on a PC.
- `smdat`: **writes** (to the Linux-owned halves of one channel, optionally
  the SMSM apps word, and the doorbell). Opens `DS` like the old kernels did,
  sends AT commands, prints the replies, closes. Only read-only commands are
  accepted unless `--unsafe`; `ATD` (dial), `AT@`, `AT$`, `AT+HTC` and `;`
  chains are never sent. `--dry-run` maps everything read-only and writes
  nothing. Tested against a fake modem process sharing a copy of a real
  dump (open handshake, replies, close, refusals), **not** against the real
  modem.

## 4. Test plan (user, with the phone running the current image)

Each step is one run; reboot between steps only if a step says so.

1. *No SIM needed, nothing written.* Copy `smemdump` to `/tmp`, run as root:
   `smemdump --peek`. Success: heap initialised, channel `DS` with modem
   `OPENING`, apps `CLOSED`. (Done once by Claude on 20 Dec; same output.)
2. *No SIM, nothing written.* `smdat --dry-run AT`. Success: prints the
   channel and "nothing written".
3. *No SIM, writes the DS channel.* `smdat AT ATI AT+CGMM AT+CPIN?`.
   Success: `OK`; `ATI` names the HTC HD2; `AT+CPIN?` says
   `+CME ERROR: 10` (no SIM). If nothing comes back (`the modem did not open
   its side` or an empty reply): `smdat --smsm AT`. If still nothing, the
   modem needs more than the SMSM word (unknown; then read `smemdump --peek`
   again and send the output).
4. *With a SIM* (phone switched off to change it; the SIM is under the
   battery): `smdat --smsm --unsafe AT+CFUN=1` (radio on; wait 6-10 s), then
   `smdat AT+CPIN? AT+CREG? AT+COPS? AT+CSQ`. Success: `+CPIN: READY`,
   `+CREG: 0,1` or `0,5`, operator name, `+CSQ` below 99.
5. *Incoming call, from another phone:* `smdat --smsm --unsafe --listen 60
   AT+CLIP=1 AT+CRC=1`, then call the HD2. Success: `+CRING: VOICE` and
   `+CLIP: "<number>"` lines. The call has no sound (no audio yet).
6. *SMS, text mode:* `smdat --unsafe AT+CMGF=1 'AT+CMGL="ALL"'` reads the SIM's
   messages. Sending (`AT+CMGS`) needs Ctrl-Z framing that `smdat` does not
   do yet.

Risks and rollback: nothing touches NAND, flash, radio firmware or NV items.
The worst case seen as plausible is a modem channel stuck half open until the
next reboot (`smdat` refuses to start if the Linux half is not `CLOSED`;
reboot the phone, hold power; battery pull if needed). `--smsm` is not
undone before a reboot. With a SIM and `AT+CFUN=1` the phone registers on the
network and transmits like any phone.

**What the user must provide:** a SIM card (mini-SIM, 2FF; any operator, a
prepaid is enough) with its PIN known or disabled; a second phone to call
and text it; for SMS sending, a number he accepts to text (may cost money);
for later data tests, the operator's APN. Emergency numbers are not part of
any test.

## 5. What a real integration needs, and how long (honest)

| Step | What | Estimate |
|---|---|---|
| A. AT from user space | `smdat` as is: proof that the modem talks | hours (tools ready) |
| B. A kernel SMD channel for AT, as a tty or rpmsg port | see below | days |
| C. ModemManager sees a modem: calls and SMS signalling, SIM, signal | udev rules for the port, AT dialect of the HTC firmware (`@HTCCSQ` notifications, generic plugin probably enough) | days to a week |
| D. Voice audio | RPC router (`RPCCALL`), audio DSP routing, headset/speaker amplifiers; shared with the sound topic | weeks |
| E. Mobile data | `CONTROL` + `DATA5` QMI-like protocol ("CE AMSS" variant in the HD2 kernels) and a net device | weeks |

Step B, the choices (believed after reading `drivers/soc/qcom/smem.c`,
`drivers/rpmsg/qcom_smd.c` and the VIC driver of the 7.1.6 tree):

- *Mainline route.* `qcom_smd` already knows exactly this layout (alloc table
  13, info 14, FIFOs 338) and `qcom_smem` accepts this SMEM header. The gaps:
  (1) `qcom_smem` demands a hardware spinlock (`hwlocks`), the 8x50 has none:
  make it optional for read-only use; (2) `qcom_smd` only creates *packet*
  channels, `DS` is a *stream* (`ctype 0x100`): add an opt-in stream mode;
  (3) the modem's SMD interrupt is VIC hardware interrupt 0, and the VIC
  driver's legacy domain maps hardware irq N to Linux irq N, so it becomes
  Linux irq 0, which the device tree interrupt code treats as "no interrupt":
  needs a polling fallback or a change of the VIC domain; (4) doorbell:
  `qcom,ipc = <&csr 0x400 0>` with a `syscon` on `0xac100000`; (5) the SMSM
  apps bits (`INIT|SMDINIT|RPCINIT|RUN`) must still be set by someone;
  (6) turn on `RPMSG_QCOM_SMD`, `RPMSG_CHAR`, `RPMSG_CTRL`. ModemManager's
  `qcom-soc` plugin already handles rpmsg ports (`DATA*` as secondary AT), a
  udev rule for `DS` would be needed.
- *Old-kernel route.* Port the 2.6.32 `smd.c` + `smd_tty.c` (about 1500 lines
  of GPL code, same layout, `/dev/smd0` as a plain tty) as a small driver:
  simpler to reason about, not upstreamable, same irq 0 problem.

Either way the first kernel step is **step A succeeding**: if the modem does
not answer AT through the channel from user space, a kernel driver will not
change that.

Sharing note for other topics: `RPCCALL` (channel 2) is clean too (modem half
`OPENING`), and the 2.6.32 kernels used it for charging, audio and PMIC, so a
Linux RPC router would serve several topics at once.
