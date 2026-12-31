# HTC HD2: audio (design notes, a read-only probe, nothing on the phone yet)

State of December 2026. Nothing here was run on the phone with sound: no
sound tests until the owner agrees. The facts come from reading the sources
and from the notes of an older project that ran a 3.0 Android kernel on the
same phone (`work/ref/akprof_status.md`, kept outside git).

## What the hardware needs

The sound does not go through a normal codec on a bus. On this phone it is
three layers, all on the radio side:

1. **ONC RPC to the modem over the SMD channel `RPCCALL`**, for the PMIC
   only: the speaker and earpiece amplifier (`pmic_spkr_*`) and the microphone
   voltage. (Step B below and the DAL section corrected an earlier belief:
   the codec routing is not RPC, it is DAL calls to the modem's `DAL00`
   channel.) The headphone amplifier is the exception: it is a plain GPIO
   (157), already described in kernel patch 0040.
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

## DAL protocol facts (sources read, nothing run on the phone yet)

Everything in this section comes from GPL kernel sources and from the log of
the older project. **Nothing was sent to the phone by this work**: the
numbers below are what the old drivers did on this same phone, not
measurements of the current boot path. What is deduced and what is unknown is
said at the end of each part.

Source key (all GPL v2, except `dal_audio.h` and friends, which are Code
Aurora BSD-3):

- **T** = `https://github.com/tytung/android_kernel_htcleo-2.6.32`, branch
  `ics` (head `e8ff2bd7dfdf`), directory `arch/arm/mach-msm/`. This is the
  HTC HD2 tree. Files: `qdsp6_1550/{dal.c,dal.h,dal_audio.h,dal_audio_format.h,
  dal_acdb.h,dal_adie.h,q6audio.c,q6audio_devices.h,audio_ctl.c,pcm_out.c}`,
  `board-htcleo-audio.c`, `board-htcleo-acoustic.c`, `dex_comm.c`, `smd.c`,
  `smd_private.h`, `clock-wince.c`, `pmic.c`, `include/mach/msm_qdsp6_audio_1550.h`.
  The makefile picks `qdsp6_1550/` for AMSS 1550 (the HD2) and `qdsp6/` only
  with `CONFIG_USING_BRAVOS_DSP`.
- **G** = `https://android.googlesource.com/kernel/msm.git/+/42bad328ba45ee4fe93216e7e99fe79a782d9155/arch/arm/mach-msm/`
  (Google's `android-msm-2.6.35`): `dal.c`, `qdsp6/*`. The same DAL transport,
  but an older audio command format. Used here only to confirm the transport.
- **L** = `work/ref/akprof_dmesg-ics-working.txt` and `work/ref/akprof_status.md`
  (older project, ICS image, working sound). Kept outside git.

### 1. The channels

Shared-memory channels (same SMEM table and same two-half layout as `DS`, see
TELEPHONY.md). From **L** (kernel log of a working ICS boot, lines 106-126):

| Table name | cid | FIFO per direction | Kernel name | Who is on the other side | Used for |
|---|---|---|---|---|---|
| `DAL_AQ_AUD` | 43 | 8192 | `DSP_DAL_AQ_AUD` | audio DSP | **audio**: streams, device switching, volume, mute |
| `DAL_AQ_VID` | 42 | 8192 | `DSP_DAL_AQ_VID` | audio DSP | video decode and encode (not needed for sound) |
| `DAL00` | 46 | 8192 | `DSP_DAL00` | audio DSP | unknown (never used by the audio code) |
| `DAL00` | 48 | 8192 | `SMD_DAL00` | **modem** | **ADIE codec** (device `0x02000029`) and **ACDB** (device `0x02000069`) |
| `DIAG` | 40 | 8192 | `DSP_DIAG` | audio DSP | DSP debug, not needed |

`smd.c` (**T**) builds the kernel name: type 0 (apps<->modem) gets `SMD_`,
anything else `DSP_`; type 1 is `SMD_TYPE_APPS_DSP`. The table entry does not
say "stream" correctly for the DAL channels, so the old kernel forces them to
stream by hand (`smd.c`: "DAL channels are stream but neither the modem, nor
the DSP correctly indicate this"). Everything on them is a byte stream with
its own message header (part 2). Two table entries share the name `DAL00`
with different types: match name **and** type.

Doorbells and interrupts (`smd.c`, **T**): the DSP channels are rung with
`CSR + 0x400 + 8 * 4` (physical `0xac100420`; the modem is number 0, `0xac100400`)
and answer with the interrupt `INT_ADSP_A11`. The number of that interrupt on
this port is not known (the file that defines it was not found); like the modem
interrupt it can probably not be used by Linux, so polling is the plan, as for
`DS`. The state words: SMSM word 2 is the DSP (N-way layout, `smem_layout.h`).

Open sequence in the log (**L**, 10.63 s): `SMD: ch 43 0 -> 1` (apps writes
OPENING), `ch 43 1 -> 2` about 100 ms later, then `dal_attach: status = 0,
name = 'DAL_AQ_AUD'` (twice: see part 3). `ch 48` the same, 11.32 s, attach
name `DAL00` (twice: ACDB and ADIE). The older kernel never closed them.

*Deduced:* the DSP and modem answer an apps OPENING like `DS`. *Unknown:*
whether these five table entries exist on our boot path at all. The log is from
a cLK/NAND ICS boot; ours is HSPL, UEFI, systemd-boot, and the modem sets up the
table, so probably the same, but `smemdump` has never been asked. Whether the
audio DSP runs at all on our boot is also unknown (nothing on the Linux side
loads firmware for it in the old kernel, so AMSS must start it: **deduced**).

### 2. The DAL framing (transport)

From `dal.c` (**G** and **T**, same code, **T** adds `dal_attach_ex`, `f6`,
`f8`, `f9`):

- Every message is a 16-byte header and a payload of at most 512 bytes. In the
  C source it is a packed struct of bit fields; on little-endian ARM with GCC
  that means two words: `w0 = length (bits 0-15, header included) | version
  (16-23, always 0x11) | priority (24-30) | async (31)`; `w1 = ddi (0-15) |
  prototype (16-23) | msgid (24-31)`; then `from` and `to`, 32-bit opaque
  handles (a pointer in the old kernel).
- `msgid`: `0x00` DDI call, `0x01` ATTACH, `0x02` DETACH, `0x80 | msgid` reply
  to that message, `0xC0` asynchronous event (no reply expected).
- The stream is read as: wait for 16 bytes, read the header, wait for
  `length - 16` more, route by the `to` field to the client. A header with
  `length < 16` is ignored, `length > 528` is a panic in the old code.
  A header is written first and then the payload (two writes; the old code has
  a FIXME that they can interleave: one thread per channel avoids it).
- **Attach.** Request `msgid 1`, `from` = our handle, `to` = 0, payload 100
  bytes: `device_id` (u32), `attach name` (64 bytes, zero unless given),
  `service name` (32 bytes, zero). Reply `msgid 0x81`, 68 bytes: `status`
  (u32, 0 = ok) and the service name (64 bytes). **The `from` field of the
  reply is the far side's handle for our client**: from then on every message
  to that client has `to` = that handle.
- **Detach.** Request `msgid 2`, `to` = the far handle, payload 4 bytes: our
  handle. Reply `msgid 0x82`, 4 bytes.
- **DDI call.** `msgid 0`, `ddi` = method number, `prototype` = how the
  arguments are laid out. The reply has `msgid 0x80`; the first reply word is
  the status. Only one call per client at a time; the old code waited 5 s
  and then called the DSP dead. The prototypes the audio code uses (payload as
  a list of u32, `len` in bytes, input buffers padded to 4 bytes):
  - `0`: `[a]` -> `[status]`
  - `1`: `[a, b]` -> `[status]`
  - `5`: `[len, bytes]` -> `[status]`
  - `6`: `[cmd, len, bytes]` -> `[status]` (the audio "ioctl")
  - `8`: `[ilen, in, olen]` -> `[status, outlen, out]`
  - `9`: `[olen]` -> `[status, outlen, out]` (get info)
  - `13`: `[ilen1, in1, ilen2, in2, olen]` -> `[status, outlen, out]` (not used by the audio code)
- Common method numbers (`dal.h`, **T**): 0 ATTACH, 1 DETACH, 2 INIT, 3 DEINIT,
  4 OPEN, 5 CLOSE, 6 INFO, 7 POWEREVENT, 8 SYSREQUEST, 9 and up = the device's
  own methods. `INFO` (ddi 6, prototype 9) returns `{size, version, name[32]}`
  (40 bytes) and changes nothing.
- **Events** arrive as `msgid 0xC0` with `to` = the client. The audio client
  puts a magic first word (`0xC00CE13E`, "cb_evt"), then `loc_evt`, `size`,
  and an `adsp_audio_event` (see part 4).

*Verified on the phone:* nothing. `tools/dalprobe.c` sends exactly this and is
tested only against `tools/fakedsp.c`, which I wrote from the same source: that
checks the code, not the protocol. *Unknown:* the bit order of the header
(assumed from GCC), what the DSP sends on its own after OPENED, and whether a
DSP that was never attached keeps state across our DETACH.

### 3. The audio client: devices, sessions, command format

The HD2 variant (`CONFIG_MACH_HTCLEO` branches of `dal_audio.h`, **T**) differs
from the Google/Code Aurora one (**G**): the command header is only
`{context, data}` and the methods are `OPEN, WRITE, READ, IOCTL, INIT, CLOSE,
FLUSH` after the common ones. Facts:

| Device | DAL id | Channel | Methods |
|---|---|---|---|
| audio DSP "AudioQdsp" | `0x02000028` | `DAL_AQ_AUD` (DSP) | 9 OPEN, 10 WRITE, 11 READ, 12 IOCTL, 13 INIT, 14 CLOSE, 15 FLUSH |
| ADIE (analog codec) | `0x02000029` | `DAL00` (modem) | 9 GET_NUM_PATHS, 10 GET_ALL_PATH_IDS, 11 SET_PATH, 12 GET_NUM_PATH_FREQUENCY_PLANS, 13 GET_PATH_FREQUENCY_PLANS, 14 SET_PATH_FREQUENCY_PLAN, 15 PROCEED_TO_STAGE, 16 MUTE_PATH (plus common 4 OPEN, 5 CLOSE) |
| ACDB (calibration) | `0x02000069` | `DAL00` (modem) | 9 IOCTL (`0x0108bb97` get device table, others unused) |

`q6audio_init` (**T** `q6audio.c`) does, in this order, and **L** shows the
same ones at 10.6 to 11.5 s:

1. `clk_get` of four codec clocks (part 6), two 4 KiB DMA pages (a table
   scratch page and a parameter page).
2. A first, dummy audio client: attach to `DSP_DAL_AQ_AUD` with device
   `0x02000028` and attach name `"AudioQdsp"`; **INIT** (method 13, prototype 5,
   16 bytes: `cb_evt 0xC00CE13E, loc_evt = (session + 1) << 16, session_id,
   processor_id = 1`); **INFO** (method 6, prototype 9).
3. The real control client the same way (that is why the log shows two
   `DAL_AQ_AUD` attaches), then **OPEN** (method 9, prototype 5, struct with
   opcode 4 "open device") and wait up to 3 s for the asynchronous OPEN event
   (id `0x0108c0d6`).
4. Attach ACDB (`0x02000069`) and ADIE (`0x02000029`) on `SMD_DAL00` (the two
   `DAL00` attaches of the log).
5. The board's analog init (part 5), then the calibration (part 4), then
   every device's volume is set to 100 % (SET_DEVICE_VOL, below).

**Audio ioctls** (method 12, prototype 6, `cmd` = ioctl id, payload = struct
starting with `{context, data}`):

| Action | id | Payload after the 8-byte `{context, data}` |
|---|---|---|
| device switch step 1 | `0x010815c4` | `old_device, new_device, class (u8 0), type (u8: 0 rx, 1 tx)` |
| device switch step 2 | `0x010815c5` | none |
| device switch step 3 | `0x01075ee7` | none |
| device volume | `0x0107605c` | `device_id, path (0 rx, 1 tx), volume (s32)` |
| device mute | `0x0107605f` | `device_id, path, mute` |
| stream volume / mute | `0x0108c0de` / `0x0108c0df` | `volume` / `mute` |
| session start | `0x010815c6` | none (`context` = session) |
| stream stop | `0x01075c54` | none |
| set device config table | `0x0108b6bf` | `device_id, phys_addr, phys_size, phys_used` (`data` = clock frequency for tx) |

**Device ids** (`dal_audio.h`): rx: handset (earpiece) `0x107ac88`, headset
mono `0x1081511`, headset stereo `0x107ac8a`, speaker mono `0x1081513`,
speaker stereo `0x1081514`, speaker+headset combos `0x108c508 / 0x108c894 /
0x108c895 / 0x108c509`, BT SCO speaker `0x1081519`, BT A2DP `0x108151a`, TTY
`0x108151c`, null sink `0x108e512`. tx: handset mic `0x107ac8d`, headset mic
`0x1081510`, speaker mic `0x1081512`, BT SCO mic `0x1081518`, TTY `0x108151b`.
Default `0x1081679`, "voice" pseudo device `0x0108df3c`. The older project saw
switching by these numbers work for the headphones (`0x107ac8a`), speaker
(`0x1081513`), BT SCO (`0x1081519`, `0x1081518`) and handset.

**Opening a stream** (`audio_out_open`, `audio_in_open`): method 9 prototype 5
with `{hdr, opcode (2 write / 1 read / 4 device), numdev 1, dev[4], stream_context
(0x02 playback, 0x20 record), format 0x0103d2fd (PCM), pblock, blocklen,
buf_max_size, priority, config, mode}` (about 80 bytes); `pblock` is the
**physical address** of a 4 KiB page holding the format block
`{channels u16, bits 16, rate u32, signed 1, interleaved 1}`. Then wait for the
OPEN event (3 s, five tries in the old code).

**Data.** Two buffers of 4096 bytes each in DMA memory (`pcm_out.c`: `BUFSZ
4096`, two buffers). A buffer is handed over with method 10 (write) or 11
(read), prototype 5, payload `{context = session, data = cookie, buffer {phys
addr, max_size, actual_size, offset 0, flags 0x04|0x08 (physical address, start
set), start/stop/preroll timestamps (s64)}}`. The DSP answers with a `BUF_DONE`
event (`0x0108c0d8`); there is also UNDERRUN (`0x0108c0d9`), OVERFLOW
(`0x0108c0da`) and the end-of-stream event. `ioctl SESSION_START` goes before the
first write; record hands both buffers to the DSP right after the start.
Close: `STREAM_STOP`, then method 14 (CLOSE) with the session number.

**Events** (`adsp_audio_dal_event`): `cb_evt (0xC00CE13E), loc_evt, size,` then
`{context, data, session, event_id, status, datalen, data[32]}`. Event ids are
the ioctl ids (every ioctl answers with an event of its id) plus the stream ones.
In **L** each volume change produced an event with `status = 20`; the old driver
prints it as a warning and goes on. What 20 means is not known.

*Unknown:* the units of the volume (the board file maps 0..100 % linearly onto
`min_gain..max_gain` such as `-2000..600` for the headset and `-1500..500` for
the speaker; they look like 1/100 dB, not checked), the meaning of status 20,
and whether the control client is needed before a stream client.

### 4. Routes, ACDB, ADIE

Playing one stream (`q6audio_open_pcm`, `_audio_rx_path_enable`, **T**) is:

1. enable the codec clock (part 6) the first time;
2. device switch on the control client: PREPARE (old, new device), STANDBY,
   COMMIT; between STANDBY and COMMIT the calibration is sent (below);
3. open the write stream (above), wait for the OPEN event;
4. **ADIE, on the modem**: `OPEN` (once, reference counted), `SET_PATH(path id,
   RX 0)`, `SET_PATH_FREQUENCY_PLAN(RX, 48000)`, `PROCEED_TO_STAGE(RX,
   DIGITAL_READY 0x0100)`, `PROCEED_TO_STAGE(RX, DIGITAL_ANALOG_READY 0x1000)`;
   path ids: handset rx `0x010740f7`, headset stereo rx `0x010740fb`,
   headset mono rx `0x010740fa`, speaker rx `0x010740fd`, speaker stereo rx
   `0x01074101`, handset tx `0x010740f6`, speaker tx `0x010740fc`, headset mono
   tx `0x010740f8`; the combined speaker+headset ids are `0x01073d83/84/88/89`.
   Stop: `ANALOG_OFF 0x0750`, `DIGITAL_OFF 0x0600`, `CLOSE` at reference 0.
   Linux sends **no codec register value anywhere**: the modem runs the ADIE
   register sequences itself behind these calls. The old `htc-acoustic` ioctl
   `ACOUSTIC_UPDATE_ADIE` is an empty stub in the HD2 board file.
5. the analog switches of the board (part 5) after the path is ready;
6. `SESSION_START`, then write buffers.

Teardown mirrors it. The older project found that closing the analog codec at the
end of a playback made the next one silent (its patch 10: do not close it).

**ACDB (calibration).** The audio DSP gets, per device and rate, a table with
`SET_DEVICE_CONFIG_TABLE` (`phys_addr` of the 4 KiB scratch page). The table
comes from one of two places (**T** `acdb_get_config_table`):

- the file `default.acdb` through `request_firmware`: magic `"ACDB1.0\0"`,
  `entry_count`, a padding word, then entries `{device_id, sample_rate,
  offset, length}` (length at most 4096, at most 1024 entries). The ICS log
  shows it used: `acdb: 588 bytes for device 607, rate 48000` (id 607 is the
  ACDB number of the mono speaker: `map_cad_dev_to_virtual` turns the device
  numbers 1, 2, 3, 5, 6, 7, 17 into 507, 208, 307, 407, 507, 607, 408). The file is about 1.5 kB (**L**: 1521 bytes);
- or, if the file cannot be loaded (`acdb_use_rpc`), a question to the modem:
  DAL device `0x02000069` method 9 prototype 8, command `0x0108bb97` (get
  device table) with the scratch page's physical address, which the modem fills.
  **That is a way to need no vendor file at all.** Not tried by anyone we know
  of on this boot path; the old code only reached it when the file was missing.

The file is a vendor file: an installer script (like `htc-leo-wifi-install.sh`)
must copy it from the owner's own Android image, never from git. The older
project copied it from the ICS system image; the folder inside the image was
not recorded, so the installer has to find it by name.

*Unknown:* whether `default.acdb` was produced by the community from the stock
tables (the "ACDB1.0" container is the HD2 port's own, not Qualcomm's), and
whether the modem's own tables are complete enough to skip the file.

### 5. The analog parts (what Linux itself must switch)

From `board-htcleo-audio.c` (**T**), the `q6audio_analog_ops` of the board:

- **Headphone amplifier:** GPIO **157** (`AUD_JACKHP_EN`), high = on, 60 ms
  after the codec path is up. A plain GPIO: it needs nothing else, that is why
  headphones were the first sound of the older project. Already in the DTS as
  a disabled fixed regulator (kernel patch 0040). Jack detect: GPIO 145, low =
  plug in (also in 0040).
- **Microphone bias:** GPIO **158** (`AUD_2V5_EN`), high = on (60 ms delay);
  counted, so the first user switches it on and the last off. In the DTS (0040).
  Plus, once at init, `pmic_mic_set_volt(1.80 V)` by RPC (below).
- **Speaker amplifier and earpiece:** the PMIC's speaker block, reached by **ONC
  RPC to program `0x30000061` ("pm_lib"), version `0x00010001`**. The phone
  does announce this program (step B above, same program and version). Speaker
  on = these `pm_lib` calls in this order (procedure numbers from `pmic.c`):
  `SPKR_EN_MUTE` (40) left 0 and right 0, `SET_SPKR_CONFIGURATION` (36: left
  channel on, right off, mono, no HPF), `SPKR_SET_MUX_HPF_CORNER_FREQ` (47,
  0.76 kHz), `SPKR_EN` (62) left 1 and right 0, `SPKR_EN_HPF` (56) on,
  `SPKR_EN_MUTE` left 1 (the source comments it "unmute"; the enum meaning was
  not checked), then 40 ms. Init, once: `SPKR_SET_GAIN` (61) +12 dB on both
  channels, the stereo, mux, HPF, USB-HPF and sink-current switches off (procs
  32, 34, 60, 50, 52, 54, 56, 58), `MIC_SET_VOLT` (30) 1.8 V. The earpiece is
  the same block with the *right* channel and HPF on. Arguments are big-endian
  u32 words after the RPC call header. **This needs the RPC router, whose first
  NULL call froze the phone**: speaker, earpiece and mic bias voltage wait
  until that is understood (Step B). Headphones need none of it.
- **BT SCO:** four pins as a PCM port between the Bluetooth chip and the DSP:
  GPIO 68 (out), 69 (in), 70 (sync), 71 (clock), function 1/2/2/2 while a
  SCO device is active, otherwise off (reference counted).
- **Aux loopback (FM radio analog input):** not through DAL. It writes a
  mailbox: `dex_comm` (`dex_comm.c`), an HTC mailbox in SMEM at offset
  `0xefe00` (physical `0x001efe00`), doorbell number 4 apps to modem, command
  `DEX_AUDIO_CALL 0x1c` with parameter `0x51` (loopback on), `0x52` (off),
  `0x53`/`0x54` (force the headset speaker on/off). Only FM and a few special
  cases use it. Not needed for the first sound; nothing here is implemented or
  tested.

### 6. Codec clocks

The old code takes four named clocks. With the clock numbers of this port's
"winceclocks" scheme (`clock-wince.c` **T**, through proc_comm
`CLK_REGIME_SEC_SEL_SPEED` then `CLK_REGIME_SEC_ENABLE`; our kernel already has
these two commands in `drivers/clk/qcom/clks-qsd8250.c` and its debugfs
`pcom_cmd`):

| Clock | regime id | speed code asked by the audio code |
|---|---|---|
| internal codec RX | **50** | 12.288 MHz (playback) = speed 9 |
| internal codec TX | **52** | rate x 256: 12.288 MHz (48 kHz) = 9, 2.048 MHz (8 kHz voice) = 1 |
| external codec (BT SCO) | **42** | 2.048 MHz = 2 |
| stereo DAC | **64** | 12.288 MHz = 9 |

**A conflict to settle first.** Our DTS (`qcom,clk-ids = <9 67 16 36 37 52 78
80 53 ...>`) gives id 52 to the USB node (clock "fs"), and USB works, while
`clock-wince.c` says 52 is the internal codec TX clock. The other ids agree
(9 = MDP, 66/67 = SDC1/SDC2, 78 = UART1DM), so at least one of the audio
numbers in that file is probably wrong (the same file has "clk = 53; // ??" and
"WTF??" comments next to the neighbours). Treat all four as unverified until a
read-only `sec_is_on` on each (step 1b of the plan) shows sensible answers.
Ids 50, 42 and 64 are not in our `qcom,clk-ids` list. *Unknown:* whether `SEL_SPEED` is accepted for them on this boot path (the
README says the modem refuses `SET_RATE` for every clock; `SEL_SPEED` is the
other command and works for the UART, patch 0074), and whether the DSP needs
`ADSP_CLK` as well (the log has no sign of it).

### 7. Memory the DSP needs

- **For sound: almost none.** The old driver used only small buffers from the
  normal DMA-coherent allocator (`dma_alloc_coherent(NULL, ...)`): two pages of
  4 KiB (table and parameters) plus two buffers of 4 KiB per stream. Physical
  addresses go to the DSP. That is a few tens of kB; the old kernel had no
  audio carve-out. So the DSP can read ordinary RAM (at least the low EBI
  region at `0x11800000`+ of that kernel). *Unknown:* any upper address limit.
- **The 35 MB arena** of the older kernel (`pmem_adsp`, `35217408` bytes at
  `0x1479f000` in the log; the board file defines `0x02900000` at `0x3d700000`)
  belongs to the **video** (`msm_q6vdec`, `msm_q6venc`, channel `DAL_AQ_VID`)
  and to the **camera** (the older project's `camsnap` registered buffers in
  it). Audio does not use it. On a 452 MB phone that is about 7.5 % of the RAM and
  it must not be reserved for sound. Reserve it, as a CMA pool, only when the
  camera or hardware video decoding is taken on.
- **What to propose in the device tree** (not applied; one small pool, in
  case a DSP address limit shows up, and it also makes the memory easy to
  find from user space for the first probes):

  ```
  reserved-memory {
          q6_audio_mem: audio@... {              /* address: pick a free 1 MiB in the
                                                    low RAM from /proc/iomem */
                  compatible = "shared-dma-pool";
                  reg = <0x... 0x00100000>;      /* 1 MiB: 256 stereo 4 KiB buffers, plenty */
                  no-map;
          };
  };
  ```
  The audio driver would then use `of_reserved_mem` through `memory-region`,
  and `dma_alloc_coherent` on its device draws from it. The first probes that
  need a physical page (the ACDB question, a first buffer) need this node, so
  it is step 7 of the plan below, not earlier.

## Design: a mainline-style driver set

Three pieces. None is written (see "Why no kernel skeleton" below).

1. **`htcleo-dal`, the transport** (`drivers/soc/`-style platform driver, DT
   node `htc,leo-dal`, `reg` = the SMD doorbell block, `memory-region =
   <&smem_mem>`, the same node style as patch 0092). It reuses
   `htcleo-smd-core.h`, which must grow one parameter: the type of the channel
   to find (modem 0 or DSP 1) and the doorbell number (0 or 8) in
   `struct smdc_env`. `tools/smdchan.h` already has the same change and is
   tested against a fake. Rules carried over from `DS`: open a free channel or
   attach to an open one, **never close**, never write the other side's fields,
   poll (no interrupt), refuse and write nothing on any surprise. API:
   `dal_attach(channel, device_id, attach_name, event_cb)`, `dal_call()` and the
   `f0/f1/f5/f6/f8/f9` helpers, `dal_detach()`. One thread of control per
   channel; calls wait 5 s at most and a timeout marks the channel dead for
   good (no retry, as the old code's "dsp is probably dead").
2. **`htcleo-q6audio`, the audio client** on top of it: control client,
   stream clients, ADIE and ACDB clients, the routes, volumes, mutes and the
   playback and record sequences of parts 3 and 4, the codec clocks, and the
   board analog helpers (GPIO 157 and 158 as regulators, already in the DTS;
   the speaker amplifier later, through the RPC client). Calibration comes from
   `request_firmware("default.acdb")`, or the modem's ACDB if the file is not
   there (parts 4).
3. **An ASoC card, so that PipeWire and the Cheip shell need nothing special.**
   One `snd_soc_component` (platform) doing `snd_pcm_ops` over the two
   4 KiB buffers (period 4096 bytes, two periods: that is what the DSP was
   given; `BUF_DONE` events advance the pointer), 16-bit stereo, rates the
   DSP accepts (to check: 8000 to 48000), playback and capture. A dummy
   codec (`snd-soc-dummy`) for the DAI. A machine driver `htcleo-audio` with
   the card name "HTC HD2": mixer controls `Master Playback Volume` (0..100,
   mapped as the board file does), `Capture Switch`, enum `Playback Route`
   (Speaker, Headset, Earpiece, BT SCO) and `Capture Route`; the headset jack
   (GPIO 145, already a `gpio-keys` switch) registered as an ASoC jack so
   the route follows the plug; DAPM supplies for the GPIO 157 and 158
   regulators. A ready-made UCM profile for PipeWire/WirePlumber ("Speaker",
   "Headphones", "Handset") finishes it. The mainline `sound/soc/qcom/qdsp6/`
   (`q6asm`, `q6adm`, APR) is a different protocol on later chips but has
   the same shape (platform component + machine driver) and is the model for
   the code layout.

**Why no kernel skeleton now.** A skeleton of the transport would be the
`DS` driver with a second channel name and no new information; a skeleton of
the ASoC machine driver would be a card with nothing behind it, and its shape
depends on things the probe has to tell first: do the channels exist on this
boot path, is the header as assumed, does the DSP answer an attach with
`DAL_AQ_AUD`, is it the Google or the HD2 command format (the log says the
HD2 one). Writing 500 lines against a guess invites patching around the first
real answer. So the branch carries the user-space probe (`tools/dalprobe.c`,
tested against `tools/fakedsp.c` by `tools/daltest.sh`), which decides all of
those. It changes `tools/smdchan.h` only to add a channel type and doorbell
number (modem behaviour unchanged, `smdat`, `smdd`, `rpcprobe` still pass
`-Wall -Wextra -Werror`).

## Ranked step plan (each step silent)

Every step before the first sound is read-only or sends only the messages
named. "Risk" is the worst I can name; none of it was seen on the phone.
Reboot after any surprise; the lead runs the steps one at a time with the log
open, and keeps a hard reset ready for 2 to 8.

| # | Step | Command (on the phone, root) | Writes | Risk |
|---|---|---|---|---|
| 1 | List the DAL, DSP and CS channels, their halves and the SMSM words | `dalprobe` (also `smemdump`, the line `other`) | nothing (read-only mapping, no doorbell page) | none |
| 1b | Ask the modem whether the four codec clocks are on (read only) | `echo 'sec_is_on 50' > /sys/kernel/debug/pcom_cmd; cat /sys/kernel/debug/pcom_cmd`, then 52, 42, 64 | proc_comm query only | low to medium: the same mailbox the clocks use all day, but no source I have ever calls `SEC_IS_ON`, so the argument (assumed: data1 = id) and the answer are guesses; skip it if the debugfs file is missing. Patch 0090 (2 s give-up) is not in the image, so a modem that stops answering would hang the phone: have the hard reset ready |
| 2 | Open the modem's `DAL00` and listen | `dalprobe -d adie -o -l 3` | our half state of the channel, doorbell 0 | low: same kind of thing as `DS`/`RPCCALL`, but a new channel; the modem is known to be touchy (two freezes) |
| 3 | Attach, INFO, detach on the modem's ADIE service | `dalprobe -d adie -a` | one ATTACH, one INFO, one DETACH | low to medium: the first DAL message ever sent; the modem froze on an RPC NULL call and on `AT+CFUN?` for causes not understood |
| 4 | Same for ACDB | `dalprobe -d acdb -a` | same | low to medium |
| 5 | Open the audio DSP's channel and listen | `dalprobe -d audio -o -l 5` | our half state, doorbell **8** | medium: the first write toward the DSP; unknown whether it runs (SMSM word 2 from step 1 tells) |
| 6 | Attach, INFO, detach on the audio DSP | `dalprobe -d audio -a` | same | medium |
| 7 | Add the reserved-memory node (part 7), reboot | DTS patch, to write | memory map only | low (a device tree change, always bootable with the previous entry) |
| 8 | Extend the probe: INIT and OPEN-control of the audio client, wait for the OPEN event (`0x0108c0d6`) | new `dalprobe` option | one session on the DSP | medium: a DSP session left open if we stop |
| 9 | ACDB table question to the modem into the reserved page (part 4) | same | modem writes 4 KiB into reserved memory | medium: the modem writes where we say: only inside the reserved node |
| 10 | Send the device volume and the config table (silent: no path, no amp) | same | DSP state | medium |
| 11 | Codec clocks 50/52/42/64 with `pcom_cmd` (`sec_sel_speed` then `sec_enable`) and back | debugfs, one at a time | proc_comm | medium: patch 0090 (give up after 2 s) is not in the image; a wrong id could hang proc_comm for good |
| 12 | ADIE path to the headset (DAL `OPEN`, `SET_PATH 0x010740fb`, plan 48000, two stages) with the amp GPIO **left off** | same | codec state | medium |
| 13 | **First sound**, headphones: amp GPIO 157 on, one stream, 1 s of a quiet tone, owner present, volume at 10 % | kernel module, later | audio | owner must be next to the phone; volume low |
| 14 | Speaker and earpiece (needs the RPC client and the `pm_lib` calls) | after Step B | audio | high until the router freeze is explained |
| 15 | Microphone, then voice, then BT SCO | later | | high |

Steps 1 to 6 need only the probe that is in this branch. A good answer to 1
(five DAL entries with DSP half in a sane state) and to 3 (attach status 0
and a service name) is the go signal for the rest; a bad one (no such
channels, DSP never OPENING, a bad header) changes the plan before any
driver is written.

## What could not be verified

- Nothing was run on the phone. Every number comes from the source files named
  above or from the older project's log; the source trees are the HD2 ICS/
  Gingerbread kernels, the firmware inside the phone may differ from the one
  they ran with (here: the AMSS the UEFI path leaves, build id `8650B--SDCAOPZM`).
- Do the DAL channels exist and are they in the state the log shows on this
  boot path; is the DSP running; the bit order of the 16-byte header; what
  `INFO` returns; the meaning of event status 20; the volume units; the
  interrupt number of the DSP (`INT_ADSP_A11`); whether the DSP addresses all
  of RAM; whether `SEL_SPEED` works for clock ids 50, 52, 42, 64; whether the
  modem's ACDB answers without `default.acdb`.
- The ASoC design is a proposal; no ASoC code was compiled.
- `dalprobe` is tested on a PC against a fake DSP that I wrote from the same
  reading (`tools/daltest.sh`, 7 checks), and compiles as a static ARM
  binary with the other tools (`tools/build.sh`).

## Earlier plan (superseded by the ranked plan above)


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
