# HTC HD2: audio (design notes, nothing implemented yet)

State of December 2026. Nothing here was run on the phone with sound: no
sound tests until the owner agrees. The facts come from reading the sources
and from the notes of an older project that ran a 3.0 Android kernel on the
same phone (`work/ref/akprof_status.md`, kept outside git).

## What the hardware needs

The sound does not go through a normal codec on a bus. On this phone it is
three layers, all on the radio side:

1. **ONC RPC to the modem over the SMD channel `RPCCALL`.** The speaker
   amplifier (`pmic_spkr_*`), the analog codec switches and the routing are
   reached this way. The headphone amplifier is the exception: it is a plain
   GPIO (157), already described in kernel patch 0040.
2. **The audio DSP (Q6, "DAL" audio).** It plays the PCM, applies the volume
   and the route. The downstream driver is `q6audio` with `dal_audio.h`.
3. **A calibration file (`default.acdb`, about 1.5 kB).** It comes from the
   Android system image. It is a vendor file: it must be read from the
   owner's own phone by an installer script, like the Wi-Fi nvram and the
   Bluetooth firmware, and never go into git.

Voice during a call is the same path (route plus volume plus "start voice")
and is only useful once the modem part of `TELEPHONY.md` is complete.

## What the older project found (useful, not copied)

- The RPC router only registers its transport on the SMD "open" event. If the
  channel is already open when Linux starts (the case after Windows Mobile or
  the boot loader opened it), the event never comes and the router sees one
  service instead of 44. The fix there was to check the channel after
  `smd_open()` and send the event by hand. Our `htcleo-smd-tty` driver
  already meets the same situation for `DS` and handles it ("attached (it was
  already open)"); the RPC side must do the same and never close the channel.
- With a working router: the speaker plays, the voice path no longer crashes
  the kernel (it ran out of memory before, because the RPC services were
  missing).
- The analog codec must not be closed at the end of a playback, or the next
  playback is silent until the route changes.
- Volume is a percentage 0..100; the RPC call refuses values above.
- Device ids seen in the downstream code: headphones `0x107ac8a`, speaker
  `0x1081513`, Bluetooth headset speaker `0x1081519` and microphone
  `0x1081518`.

## Step A, read only (29 Dec 2026, image 12, fresh boot)

`smemdump` shows `RPCCALL` (channel 2, 8192-byte FIFOs, packet kind not
known yet) as: apps CLOSED, modem OPENING, both FIFOs empty. This is the same
fresh state `DS` had before the tty driver opened it, so the same method
applies: open only when the modem half says OPENING, write only our own half,
never close. The channels `DIAG`, `CONTROL` and `DATA1..` are also
CLOSED/OPENING and must be left alone.

## Step B, first results (29 Dec 2026, image 12)

Tool: `tools/rpcprobe.c` (user space, same library as `smdat`/`smdd`; opens
`RPCCALL` once, never closes it).

- Opening works: apps OPENED, modem OPENED. Listening alone: the modem sends
  one router frame, a HELLO (32-byte header of 8 little-endian words, then a
  20-byte control message; command 2, rest zero).
- After our own HELLO (same bytes) the modem announces **37 servers** in one
  burst, as NEW_SERVER control messages (command 4, then program, version, pid
  0, cid 1). Programs seen: 0x30000000 (cm), 0x30000003 (wms),
  0x30000005 (misc_modem_apis), 0x3000000c (i2c), 0x3000000e (nv),
  0x30000012 (pbmlib), 0x30000014 (mvs), 0x30000016 (gsdi), 0x3000001b (uim),
  0x30000024 (smd_port_mgr), 0x30000025 (bus_perf), 0x3000003b (diag),
  0x30000043 (rfm), 0x30000048 (time_remote_atom, version 0x00010002),
  0x3000005e (ftm_bt), 0x30000060 (pmapp_gen), 0x30000061 (pm_lib, version
  0x00010001), 0x30000066 (tlmm_remote_atom), 0x30000089 (vbatt_remote)
  and others. Names come from the public table `smd_rpc_sym` of the Android
  msm kernel tree.
- **No audio program is announced** (no audmgr 0x30000013, no snd 0x30000002,
  no adsp 0x3000000a/b). Sound on this phone is therefore not an ONC RPC
  service of this router: it is the DAL channels of the audio DSP (see the
  older project's `q6audio` / `dal_audio`), which are other SMD channels. The
  RPC router is still needed (pmic speaker amplifier, time, battery), but the
  audio client has to talk DAL.
- **The NULL call froze the phone.** One data frame (RPC call, procedure 0)
  to the program 0x30000048 (time_remote_atom) at address 0/1: the tool
  printed the frame it sent, then ping still answered but sshd stopped
  answering and did not come back in 3 minutes (same signature as the freeze
  after `AT+CFUN?` on the AT channel). Hard reset needed. Do not repeat this
  call. `FREEZE.md` section 4: that frame had no pacmark (the 4 bytes the router
  puts in front of an RPC message), so it was not a valid call; `rpcprobe` is
  fixed, and only `FREEZE.md` section 8 says how to repeat it safely. Open question: is the destination address (pid 0, cid 1 from the
  announcement) right, and is the freeze caused by what the modem does next
  rather than by the call itself.

## Plan (each step small, each step keeps the phone safe)

A. `RPCCALL` first, read only: look at the channel in shared memory with
   `smemdump` (state of both halves) before writing anything. Same rules as
   the modem: write only our own half, never close.
B. A small RPC router driver (client side only) that can call one harmless
   remote procedure, for example read a version. Test with a log, no sound.
C. The DAL audio client: open the audio device, switch route, set volume,
   with PCM left out. Check the answers.
D. PCM to the DSP through a buffer in shared memory, behind a normal ALSA
   card, so that the Cheip shell and PipeWire need nothing special.
E. Voice calls, after TELEPHONY.md is done.

Steps A to C can be tested without sound. Step D is the first one that makes
noise and needs the owner next to the phone.

## Cheaper partial route: Bluetooth audio

A2DP to a headset needs no DSP: BlueZ and PipeWire encode in software on the
CPU (Scorpion, 998 MHz: SBC is cheap enough) and send it over the UART the
Bluetooth chip already uses. The remaining work is image packages (BlueZ audio
plugin, PipeWire) and a headset to try. Hands-free (SCO) voice is different:
it needs the chip's PCM pins routed through the audio DSP.
