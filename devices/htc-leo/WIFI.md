# HTC HD2: Wi-Fi

How the HD2's Wi-Fi works with Linux, what is missing from the image and how
to put it on the phone. Everything marked **checked** was read on the running
phone (kernel 7.1.6) or in the kernel sources of this port in December 2026;
**believed** means not tried on the hardware.

## Current state (29 December 2026, image 12)

Wi-Fi works once the nvram is on the phone: scan, WPA2 connection to a hotspot,
ping about 20 ms, a 3 MB transfer in about 2 s. Two things changed after the
summary below was written:

- Patches 0010, 0011 and 0012 were booted. They did **not** remove the
  first-start failure (`brcmf_bus_started: failed: -110`): the real cause is
  still unknown. Loading the driver a second time after boot works, so the
  service `htc-leo-wifi-reload` (package `cheip-device-htc-leo`) does it once
  when `wlan0` is missing 45 s after boot; `wlan0` is there about 70 s after
  power on.
- The installer works on a release image too: `--root DIR` writes the nvram to
  the card's mounted root partition (no ssh needed). Over USB it needs the
  devel image (user `cheip`, known password). See [README.md](README.md).

The made-up MAC address: the script writes `macaddr=` with a random
locally administered address (bit `0x02` of the first byte set, so it is not a
maker's address). It prints it; give the same one again with `--mac`.
The sections below are the working notes of the bring-up; where they say "not
yet booted" or "do not reload the driver", read the points above first.

## Summary of 23 December 2026 (image 7, measured on the phone)

1. **The chip, the power sequence, the pins, the clock and the firmware were
   all fine.** What stopped it (`enable F2: err=-62` after 3 s, firmware
   downloaded and verified) was the **nvram text: it has no `macaddr=` line.**
   The firmware boots, prints on its console `wl0 ... Failed to init wireless
   side, err: 21` and never raises the "function 2 ready" bit. The BCM4329 of
   this board has no MAC of its own (no SPROM/OTP address), the host must give
   one. With one line `macaddr=02:...` added (a made-up locally administered
   address) to the community nvram: F2 ready in 60 ms, firmware
   `BCM4329/3 wl0: Sep 2 2011 14:48:19 version 4.220.48`, `wlan0` appears,
   `iw dev` lists it, `iw dev wlan0 scan` sees networks. (All the earlier
   variants of the nvram -- xtalfreq, no gpout, boardflags, ccode -- were tried
   without a MAC, which is why none of them did anything. The SDIO clock,
   1/4 bit and pin mux were never the problem.) How it was found: a debug
   copy of `brcmfmac` that, after the failed F2 enable, reads the firmware's
   own console buffer (address from the `sdpcm_shared` word at the end of the
   RAM) over SDIO.
2. **A second defect makes the first firmware command time out, one driver
   load out of two** (`brcmf_bus_started: failed: -110`). Measured: in the bad
   case the host-wake line (GPIO 152) stays low, the chip's `intstatus` is
   `0xc0` (frame waiting + mailbox data) and the host never got an interrupt,
   because the GPIO driver only knew edges and the chip holds the line low
   until the host has read its status: an event that arrives while the line is
   already low gives no edge. Setting the "interrupt pending" flag by hand and
   waking the driver's work item made the answer (31 bytes) appear at once. The
   same GPIO code also had a typo (`0x103` instead of `0x104` for the status
   register of GPIO 122-152, an unaligned read that mixes bytes of two
   registers). Patches **0010** (level interrupts, status register, no polarity
   re-arm on level) and **0011** (device tree: host-wake is a high level, as in
   the HTC kernel) are in `kernel/`. **Not yet booted**: they are compiled and
   apply on the pristine tree; the level mode of the TLMM was checked live on
   GPIO 152 through `/dev/mem` (edge bit cleared = status follows the line, the
   polarity bit chooses which level counts), but the whole path (interrupt
   -> `brcmfmac`) needs an image.
3. **Update of 31 December:** 0010, 0011 and 0012 are in images 8 to 12 and
   did **not** cure the boot failure. A reload after boot works. See "Why
   the first start fails" for the ranked causes, patches 0013/0014 (in
   `kernel/pending/`) and the phone experiments.

## What the chip is (checked)

| | |
|---|---|
| Chip | Broadcom **BCM4329**, revision 3 (`brcmfmac: using brcm/brcmfmac4329-sdio for chip BCM4329/3`), the 802.11 b/g/n + Bluetooth + FM chip |
| Bus | SDIO on the first MMC controller (`sdcc1`, `a0300000.mmc`), SDIO id `02d0:4329`, three functions; 4 bits, 24 MHz, 3.0 V (`/sys/kernel/debug/mmc1/ios`) |
| Driver | `brcmfmac` (module, `CONFIG_BRCMFMAC_SDIO`), NetworkManager + `wpa_supplicant` on the image |
| Power / reset | GPIO 129 is the chip's SHUTDOWN_N (device tree `mmc-pwrseq-simple`, `reset-gpios`, active low; debugfs shows `gpio-129 reset out hi`, that is: chip on). Same pin and same 100 ms delay as the downstream HTC kernel (`HTCLEO_GPIO_WIFI_SHUTDOWN_N 129`, `board-htcleo-mmc.c`) |
| Interrupt | GPIO 152 (`WL_HOST_WAKE`), **high level** (patch 0011, needs 0010), `interrupt-names = "host-wake"`. Same as downstream (`IORESOURCE_IRQ_HIGHLEVEL`). Before 0010/0011 the port used a falling edge, which loses events (see the summary). `brcmfmac` programs the chip's separate interrupt pin for the polarity of the flag. With the driver unloaded the line sits low (checked), so a high level does not storm while the chip has no firmware. |
| Rails | `rftx-a/b`, `wlan-a/b`, `msme1-a/b` always on (device tree). Downstream only switches `rftx` for the Wi-Fi (the `wlan` and `msme1` lines are commented out in `board-htcleo-mmc.c`). Harmless as far as seen, not proven necessary. |
| Clocks | SDC1: modem clocks 66 (card) and 17 (bus), rate left by the modem (24 MHz seen) |

### Files the driver asks for (checked in `dmesg` and in `firmware.c`)

1. Firmware `brcm/brcmfmac4329-sdio.bin`: **already on the image**
   (`linux-firmware-brcm`, a dependency of `cheip-device-htc-leo`; stored as
   `brcmfmac4329-sdio.bin.zst`, 169 226 bytes, the kernel reads `.zst`).
   It is the `4329b1 ... Version: 4.220.48.0, 2011-09-02` build (read from
   the same file of the PC's linux-firmware, same size; the copy on the
   phone itself was not unpacked, there is no `zstd` there).
2. Board settings, the **nvram**, a text file. The kernel tries, in this order:
   `brcm/brcmfmac4329-sdio.htc,leo.txt` (board name = first word of the
   device-tree `compatible`, **checked**: `htc,leo`) and then
   `brcm/brcmfmac4329-sdio.txt`. This one is **not** on the image and
   linux-firmware has no file for it. Without it:

   ```
   brcmfmac mmc1:0001:1: Direct firmware load for brcm/brcmfmac4329-sdio.txt failed with error -2
   brcmfmac: brcmf_sdio_htclk: HT Avail timeout (1000000): clkctl 0x50
   ```

   and no `wlan0` (`nmcli`: `WIFI-HW missing`). The chip cannot start its clock
   without the crystal frequency that the nvram gives (`xtalfreq`), and, as
   found on 23 December, **the firmware does not finish its start without a
   `macaddr=` line** (see the summary above).
3. A `.clm_blob` is **not** asked for by this chip (optional, 4329 has none).

## Where the nvram comes from

An nvram is a few hundred bytes of `key=value` lines: crystal, antenna and
power-amplifier settings, and the MAC address. The HD2 never had a file of
its own in Android: the HTC kernels read it from the bootloader or from a
string inside the kernel.

- **The HD2 community kernels carry it as text in their source**
  (`arch/arm/mach-msm/board-htcleo-wifi-nvs.c`, string `hardcoded_nvs`:
  `sromrev=3`, `boardtype=0x4b9`, `xtalfreq=37400`, `ccode=ALL`, and so on). The same
  text is in `marc1706/android_kernel_leo_3.0.16`,
  `tytung/android_kernel_htcleo-2.6.32` and Dorimanx's tree (checked: the two
  first are identical). The installer script cuts it out of that public
  GPL source on your PC. It is a generic board description, not the
  calibration of your own unit (**believed**: the values look like the
  Nexus One's reference file, I could not prove where they come from).
  The ChromiumOS generic BCM4329 file used on 19 December also started the
  chip and scanned.
- **Your own file**: if you have a backup of your phone's Android ROM with a
  file like `/system/etc/wifi/nvram.txt` or `/proc/calibration` content,
  pass it with `--nvram FILE`. The original Windows Mobile calibration is
  not a text file and cannot be used as is.
- **MAC address: required.** The board has no address of its own for the
  chip (**checked**: without a `macaddr=` line the firmware stops with `err:
  21`). Downstream the host appends the real MAC to the nvram text: it is read
  from the NAND (block 505, offset 40, 6 bytes; the Bluetooth address is in
  the same block, page 6; `htcleo_nand.c`, **checked** in the source, and the
  Android log prints `Device Real Wifi Mac Address`). This port has no NAND
  driver, so Linux cannot read it. Ways to know it: an old backup of the NAND
  or of the Android `dmesg`, or Windows Mobile (Wi-Fi settings, advanced). The
  installer script now adds a `macaddr=` line by itself: the one you give with
  `--mac AA:BB:CC:DD:EE:FF`, else the one already in the installed file, else a
  random locally administered one (printed). Any valid unicast address makes
  the chip work; only the address seen by your router changes.

No nvram, firmware or calibration file is kept in this repository, and
`tools/htc-leo-wifi-install.sh` never stores one there.

## Install (on the PC)

Two ways: the devel image over USB (the commands below, `--iface`), or, for any
image, the card in the PC: `htc-leo-wifi-install.sh --root /mnt/hd2root` with
the card's second partition mounted there (see [README.md](README.md), step 5).
The release image has no ssh, so only the second way works for it.

Read-only look first, nothing is written:

```sh
devices/htc-leo/tools/htc-leo-wifi-install.sh --check --iface <interface of the HD2>
```

(`ip route get 172.16.42.1` and `journalctl -k | grep "Product: HTC HD2"`
tell which interface is the HD2 when another phone with the same address is
plugged in; the script also refuses to go on if the phone does not answer
"HTC HD2" for `/proc/device-tree/model`.) Then:

```sh
devices/htc-leo/tools/htc-leo-wifi-install.sh --iface <if> --dry-run   # PC only: download, check, show
devices/htc-leo/tools/htc-leo-wifi-install.sh --iface <if>             # writes ONE file on the phone
```

It writes `/lib/firmware/brcm/brcmfmac4329-sdio.txt` (through ssh and
`sudo` on the devel image, or `--root` with the card in the PC) and compares the SHA-256 on both sides. Options:
`--mac auto|keep|AA:BB:CC:DD:EE:FF|random` (default `auto`, see above),
`--nvram FILE`, `--name brcmfmac4329-sdio.htc,leo.txt`, `--country FR`.

**Roll back:** delete `/lib/firmware/brcm/brcmfmac4329-sdio.txt` (on the card
mounted in the PC, or on a devel image with `sudo rm`) and restart. The image is then as before (no Wi-Fi, nothing else changes).

The driver only reads the file when it starts at boot, so **restart the
phone** after installing. (Unbinding and rebinding the SDIO function might
work without a restart, **not tried**; earlier notes say that unbinding the
wrong MMC device or switching modem clocks off froze the phone, so do not.)

## Test plan: join a WPA2 network

1. `--check` (before): shows the two `brcmfmac` errors above, `WIFI-HW missing`.
2. Install (one change), restart.
3. `--check` (after). Success so far: no `HT Avail timeout`, no `enable F2`
   error; a firmware line `brcmf_c_preinit_dcmds: Firmware: BCM4329/3 wl0: Sep
   2 2011 14:48:19 version 4.220.48` (seen on this phone, with `debug=0x90006`);
   `wlan0` in the list; `nmcli device` shows `wlan0 wifi disconnected`.
   Read the MAC: `ip link show wlan0` (NetworkManager may show a random one
   when it scans; the nvram one is the permanent address, `ethtool -P wlan0`
   or `/sys/class/net/wlan0/address` before NetworkManager touches it).
4. On the phone: the shell's network screen lists networks (it calls
   `nmcli device wifi list`); choose a 2.4 GHz WPA2-PSK network (the
   BCM4329 has no 5 GHz) and type the password. With ssh instead:
   `nmcli device wifi connect "<ssid>" password "<password>"`. The shell
   itself writes a NetworkManager profile through the helper
   (`cheip-helper wifi-connect`), the password never goes on a command line.
5. Success: `nmcli device` says `wlan0 wifi connected`, `ip addr show wlan0`
   has an address, `ping -c3 <router>` answers, the signal bars show in the
   shell. Then a bigger transfer (a few MB) to see that it does not stall.

### If it does not work

| Sign | Likely cause |
|---|---|
| `HT Avail timeout` again with the file present | file not read (name, restart missing) or wrong `xtalfreq`; check `dmesg` for `Direct firmware load` lines |
| `enable F2: err=-62` after 3 s, firmware and nvram verified | the nvram has no `macaddr=` line (re-run the installer: since 23 Dec it adds one), or the firmware stops for another reason: load the driver with `debug=0x90006` and a build that prints the firmware console (see below) |
| `brcmf_bus_started: failed: -110`, `resumed on timeout`, no `wlan0` | before 0010 + 0011: the lost level on the host-wake interrupt (one load out of two). With them, still seen at every boot and not after a reload: see "Why the first start fails" |
| Other `brcmfmac` errors, SDIO timeouts (`-110`) | bus, clock or power rather than the nvram; keep the whole `dmesg` |
| Networks listed, connection always fails, an AP on channel 12 or 13 | the kernel is in the world regulatory domain (`iw reg get` says `country 00`: channels 12-13 are passive only). The kernel could not read `regulatory.db` at boot (`cfg80211: failed to load regulatory.db`, **checked**: it is built in and starts before the root file system). Run `sudo iw reg reload; sudo iw reg set FR` (or `--country FR` in the installer); not kept after a restart. A permanent fix is not written yet. |
| Association works, then traffic stops after a while | lost host-wake interrupt (GPIO 152, patches 0010/0011 not applied or not working); look at `/proc/interrupts` for `brcmf_oob_intr` (before the fix its count equalled the headset jack's: both lines were reported together by the buggy status read) and `dmesg` for `brcmf_sdio_dpc` timeouts. A fallback without any GPIO interrupt: remove `interrupts`/`interrupt-names` from the `wifi@1` node and `sd_oobonly=1` from the nvram, then `brcmfmac` uses the SDIO in-band interrupt, which the MMC core polls (slower; **not tried**). |
| Connects, very slow, CPU at 100 % | the MMC controller runs in PIO (no DMA) on this port; expected |
| "Wrong password" with the right password | the shell turns every secrets error into that message; try `nmcli device wifi connect` over ssh to see the real one, and read `logread` and `dmesg` |

## Reloading the driver

`rmmod brcmfmac_wcc brcmfmac` then `modprobe brcmfmac` after a failed boot
works (wlan0, scan, WPA2, ping, measured on images 8 to 12) and is what the
`htc-leo-wifi-reload` service does. Earlier, with the edge interrupt, it was
a bad test bed: the first command timed out one time out of two, and
overlapping a reload with a probe still running (a second `insmod` while the
first one fails) ended in an oops in the firmware-loading worker, which left
the module stuck (`refcnt 1`) and the chip silent until the next restart. So:
one reload at a time, wait for the first probe to end. The chip is reset by
the GPIO 129 sequence only when the MMC host powers up, not by a reload.

## Why the first start fails (analysis of 31 December, nothing run on the phone)

**State.** Images 8 to 12 carry 0010, 0011 and 0012 and still fail at every
boot (3 boots of 3 measured on image 8): `brcmfmac` is loaded by udev about
10 s after power-on, the firmware is downloaded, `enable F2` works, one
`brcmf_sdio_isr` runs right after the interrupt is registered, nothing more
comes after the first control frame, and 2.5 s later `brcmf_bus_started:
failed: -110`. A reload after the failure works at once (wlan0, scan, WPA2,
ping; the interrupt counter then moves). The `htc-leo-wifi-reload` service
only does that reload (wlan0 shows up 60-70 s after boot).
**The cause is not proven.** What follows is read from the sources and from
earlier logs; the ranking is a judgement, not a measurement.

### What was compared with the downstream HTC kernel (read in the sources)

- Power: downstream `htcleo_wifi_power` (`board-htcleo-mmc.c`): pad config,
  50 ms, RFTX rail, 100 ms, WL_REG_ON (GPIO 129) high, 100 ms. Ours already
  has `mmc-pwrseq-simple` (`reset-gpios` 129, `post-power-on-delay-ms` 100,
  `power-off-delay-us` 100000) and the rails always on. So the "pwrseq is
  missing" idea does not apply here. The Android framework starts the card
  detection about 1 s after power-on (ICS log: power 47.5 s, detect 48.6 s);
  we are at about 10 s.
- Pads: downstream CMD 8 mA pull-up, DAT 4 mA pull-up, CLK 8 mA no pull,
  GPIO 152 input no pull. Ours had CMD at 4 mA (patch 0014 matches it).
- 32 kHz clock: downstream does nothing for it, and our device tree has no
  `lpo` clock (`brcmf_of_probe` takes it as optional).
- Interrupt: downstream is a high level, as ours since 0011.

### Ranking (judgement)

| # | Hypothesis | Weight | For | Against |
|---|---|---|---|---|
| 1 | The control path stalls in `brcmfmac`: the work item waits for an interrupt that never comes (for example the clock-available interrupt of the `CLK_PENDING` path, or one lost host-wake event) | about 45 % | stock `brcmf_sdio_htclk()` goes to `CLK_PENDING` and the DPC calls `bus_sleep(false, true)`; `bus->poll` is hard coded off, so nothing ever retries; the last line in the bad boots is the control frame being sent | a reload works with the same code, so something differs at boot |
| 2 | First run of a cold chip, or boot-time load and timing (the chip is slow right after the firmware starts; many services start together) | about 25 % | the reload only happens later, on a settled system; a pause experiment on Dec 23 changed the outcome | not measured |
| 3 | Runtime PM / clock RPC through the modem (`mmci_runtime_suspend` switches the host clock off after 50 ms; `proc_comm` gave up with -110 on other occasions) | about 10 % | the host also logs a -110 resume error | not seen in the same boot as the failure |
| 4 | Power and reset sequence | about 5 % | | chip enumerates, takes about 270 KB of firmware, F2 ready |
| 5 | SIRC/VIC plumbing (side bug, see below) | about 5 % | real defect in `irq-msm-sirc.c` | a reload would not heal it |
| 6 | 32 kHz LPO | about 3 % | | downstream has none |
| 7 | nvram/firmware order | about 2 % | | the same files give a working start on reload |

### What the patches do

- **0013** (`kernel/pending/`): while a control frame is in flight, if no
  wake-up comes within `ctl_poll_ms` (default 50 ms), the driver asks the
  dongle for its status itself (queues the work item with the interrupt flag
  set), prints once `no <what> after N ms (clkstate ..., oob irq enabled ...,
  interrupts so far ...)`, and, if the answer then arrives, `control answer
  found after N poll(s): the out-of-band interrupt did not come in time`.
  `ht_pend` (default 0) stops the `CLK_PENDING` wait. This is both a fix
  candidate for hypothesis 1 and a probe: the log tells which case it is.
  Module parameters: `ctl_poll_ms=0 ht_pend=1` restores the stock behaviour
  (A/B on the same image). Compiled for armv7 with the phone config, no
  warning with `W=1`; **not run**.
- **0014** (`kernel/pending/`): CMD pad 8 mA as downstream and
  `post-power-on-delay-ms` 200. Neither is known to be the cause. `dtc`
  compiles the three htc-leo dts. **Not run.**
- `tools/htc-leo-wifi-diag.sh`: read-only snapshot (see the commands below).

### Side findings (not patched)

- `drivers/irqchip/irq-msm-sirc.c`, `sirc_irq_handler`: when the status is 0
  it returns before `chained_irq_exit`, which would leave the VIC cascade
  masked. Latent, probably not this bug. The summary interrupt type is never
  programmed (one-cell device tree).
- Reading CCCR 0xF0..0xF3 with `sdio_f0_readb` from a debug build froze the
  phone twice (hardware reset after about 1 minute). Cause unknown; avoid.

### Experiments on the phone, in order (the lead runs them)

Risk: R0 reads only, R1 a reboot or a driver load, R2 a driver unload. None
touches the radio, the SD card or the modem.

1. **R0, after a failed boot and before any reload** (do not start the
   reload service first; stop it from the boot sequence once if needed):
   `sudo sh htc-leo-wifi-diag.sh > /tmp/diag-after-boot.txt`. It prints the
   interrupt counters twice, the GPIO 128/129/146/152 state, the TLMM
   registers (below), the runtime PM state of both MMC hosts and the module
   parameters. Reading by hand: `devmem 0xa9000864` (line levels, bit 30 =
   GPIO 152), `devmem 0xa9000904` (status), `devmem 0xa90008c4` (enable),
   `devmem 0xa90008a4` (polarity), `devmem 0xa9000884` (edge); GPIO 129 is
   bit 7 of the same registers (`devmem` needs `/dev/mem`; the registers
   were read this way on 23 December).
2. **R1, trace of the failing boot**: `/etc/modprobe.d/brcmfmac-debug.conf`
   with `options brcmfmac debug=0x20116`, reboot, `dmesg > boot-trace.txt`
   (mask: TRACE|INFO|CTL|INTR|SDIO). Remove the file afterwards. Expected
   lines: (a) `CLKCTL: set PENDING` then a control-frame timeout and no
   `rxctl` line: hypothesis 1, clock-pending deadlock. (b) `ctrl_frame
   complete`, `rxctl` entered, `resumed on timeout`, and no further
   `OOB intr triggered`: hypothesis 1, lost interrupt. (c) every command goes
   out and the answer never comes: hypothesis 2 or 3.
3. **R1, 0013 without a new image** (cheapest): boot with brcmfmac
   blacklisted (a `blacklist brcmfmac` file in `/etc/modprobe.d/`, so the
   first start happens in the same conditions as the failing boot as far as
   possible, then load by hand right away, about 10 s after power-on; the
   `htc-leo-wifi-reload` service must be stopped for this test): `sudo insmod /lib/modules/$(uname -r)/.../brcmutil.ko` if it
   is not loaded, then `sudo insmod brcmfmac-0013.ko` (built out of tree for
   the phone config, vermagic `7.1.6 preempt mod_unload modversions ARMv7
   p2v8`; it carries 0012 too; a config mismatch only gives a refused load).
   Expected: `no control answer after 50 ms ...` followed by `control
   answer found after N poll(s)` (the interrupt was lost, 0013 heals it, go to
   step 7), or a timeout even when polled (the chip is silent: hypotheses 2
   or 3). The module file is outside git:
   `work/wifi-cause/brcmfmac-0013.ko` (a vendor-free build of GPL code).
4. **E1, boot-time contention**: blacklist `brcmfmac` at boot, load it by
   hand at T+90 s (`sudo modprobe brcmfmac`). Works: the problem is boot
   timing or load (hypothesis 2). Fails: cold-chip state or a defect that a
   second try heals.
5. **E2**: after a failed boot, reload right away at T+15 s, not later. If it
   fails at T+15 s and works at T+90 s: time or load.
6. **E3, runtime PM** (hypothesis 3): before loading the module,
   `echo on | sudo tee /sys/bus/amba/devices/a0300000.mmc/power/control`.
   If boot then works, keep the host awake in the driver (0090 turns an RPC
   hang into a -110 line; look for `proc_comm` lines in `dmesg`).
7. **A/B on the new image**: `options brcmfmac ctl_poll_ms=0 ht_pend=1`
   (stock) against the default. The failure is proven fixed only when
   10 cold boots in a row give `wlan0` without the reload service.

### How to move the patches into the image and drop the service

1. Move `0013-...patch` and `0014-...patch` from `kernel/pending/` to
   `kernel/`, add them to `source=` and `sha512sums=` in `kernel/APKBUILD`
   (sha512 of the files begins `aa0292719c0d1fd11565` for 0013 and
   `49ba1967994f37bbcb7b` for 0014), raise `pkgrel`. If only 0013 is wanted,
   leave 0014 out; they are independent.
2. Build the image, run 10 cold boots (step 7), save the `dmesg` of the first.
3. Only then remove `htc-leo-wifi-reload` (`pkg/htc-leo-wifi-reload.initd`)
   from the package and the image. Keep it until then.

If step 3 shows a silent chip (hypotheses 2 or 3), the plan B is in the
driver or in the device tree: retry the firmware start once inside the
kernel, or load the module later, or forbid runtime PM for the host. Not
written.

## What is not known yet

- The real cause of the boot failure (0010 + 0011 + 0012 are booted and do
  not fix it; see "Why the first start fails" and the experiments there) and
  whether 0013 removes the need for the reload service. Whether traffic stays
  stable over time.
- Whether the community nvram gives a good association and range (TX power
  is set from its `pa0*`/`maxpwr` values). Nothing was associated: only a
  scan (`iw dev wlan0 scan`) was done, no network was joined.
- The unit's real MAC (any valid one works, see above).
- The PMIC rails: the device tree turns on `rftx-a/b` (ids 11, 12), `wlan-a/b`
  (15, 16) and `msme1-a/b` (2, 3). Downstream switches only `RFTX` for the
  Wi-Fi. By the numbering of the old Qualcomm vreg table (believed, not
  checked here) 12, 16 and 3 are other rails (rfrx1, usb, msmc1), so only
  `rftx-a` is certainly the Wi-Fi one. The Wi-Fi works with all of them on;
  trimming them is untested.
- Power save and wake-up from suspend (separate topic: needs the SDIO
  function to keep power and the wake interrupt).
- Bluetooth shares the chip (its UART lines are another topic).
- `cfg80211: failed to load regulatory.db` at boot (the file is not available
  that early): channels 12-13 stay passive until `iw reg set FR`.

## Debug recipe that found the MAC problem

`CONFIG_BRCMDBG=y` is on in the kernel. `modprobe brcmfmac debug=0x90006`
prints the whole start-up. The firmware's console is not printed by the
stock driver while the bus is not yet up, but its text sits in the chip's RAM:
the last word of the RAM is the address of the `sdpcm_shared` structure, its
6th word the address of the console structure (buffer address, size, index at
offset 8). A throw-away patch of `brcmf_sdio_firmware_callback` (read CCCR,
`intstatus`, the RAM words and the console buffer after `sdio_enable_func`
fails) printed the banner and `Failed to init wireless side, err: 21`.
Modules were built out of tree against the phone's own `/proc/config.gz`
with gcc 15 (see the port notes); the debug patch is not kept in the
repository.

## Result of patch 0013 on the phone (1 Jan 2027, image 15)

With the reload service switched off (runlevel link removed), five cold boots
in a row (first one not counted: it was the old boot): `wlan0` present at the
first load every time, no `HT Avail timeout`, no `resumed on timeout`. The
kernel log shows the reason: `brcmf_sdio_ctl_poll: no control answer after 50
ms (clkstate 0, oob irq enabled 1, interrupts so far 1): asking the dongle` and
`control answer found after 1 poll(s): the out-of-band interrupt did not come
in time`. So the dongle does answer; it is the host-wake interrupt that is lost
(it counted one interrupt in total), and the driver now reads the answer
itself. The hypothesis of the trace (idle watchdog puts the bus to sleep while
the command is in flight) is consistent with it. A scan lists neighbouring
networks. Not tested yet: a connection over many hours, and why the out-of-band
interrupt does not arrive (pin or level; the real fix would be there).
