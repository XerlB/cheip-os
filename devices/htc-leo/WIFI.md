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
3. Do **not** unload and reload `brcmfmac` on the running phone to test
   (`rmmod brcmfmac_wcc brcmfmac` then `modprobe`): see "Reloading the
   driver" below.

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
| `brcmf_bus_started: failed: -110`, `resumed on timeout`, no `wlan0`, host-wake line (GPIO 152) low | the lost level on the host-wake interrupt: needs the kernel patches 0010 + 0011 (without them: one boot or load out of two) |
| Other `brcmfmac` errors, SDIO timeouts (`-110`) | bus, clock or power rather than the nvram; keep the whole `dmesg` |
| Networks listed, connection always fails, an AP on channel 12 or 13 | the kernel is in the world regulatory domain (`iw reg get` says `country 00`: channels 12-13 are passive only). The kernel could not read `regulatory.db` at boot (`cfg80211: failed to load regulatory.db`, **checked**: it is built in and starts before the root file system). Run `sudo iw reg reload; sudo iw reg set FR` (or `--country FR` in the installer); not kept after a restart. A permanent fix is not written yet. |
| Association works, then traffic stops after a while | lost host-wake interrupt (GPIO 152, patches 0010/0011 not applied or not working); look at `/proc/interrupts` for `brcmf_oob_intr` (before the fix its count equalled the headset jack's: both lines were reported together by the buggy status read) and `dmesg` for `brcmf_sdio_dpc` timeouts. A fallback without any GPIO interrupt: remove `interrupts`/`interrupt-names` from the `wifi@1` node and `sd_oobonly=1` from the nvram, then `brcmfmac` uses the SDIO in-band interrupt, which the MMC core polls (slower; **not tried**). |
| Connects, very slow, CPU at 100 % | the MMC controller runs in PIO (no DMA) on this port; expected |
| "Wrong password" with the right password | the shell turns every secrets error into that message; try `nmcli device wifi connect` over ssh to see the real one, and read `logread` and `dmesg` |

## Reloading the driver (do not, on a running phone)

`rmmod brcmfmac_wcc brcmfmac` then `modprobe brcmfmac` is how it was tested
on 23 December, and it is a bad test bed: with the edge interrupt the first
command after a reload times out one time out of two (the host-wake line is
left low by the chip), and overlapping a reload with a probe still running
(a second `insmod` while the first one fails) ended in a kernel oops in the
firmware-loading worker, which kept the module stuck (`refcnt 1`) and left
the chip not answering on SDIO (`probe ... failed with error -110`) until the
next restart. One change, then a restart (the chip is reset by the GPIO 129
power sequence only when the MMC host powers up).

## What is not known yet

- Whether patches 0010 + 0011 make every boot bring `wlan0` up (the level
  interrupt path is not booted yet) and whether traffic stays stable.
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
