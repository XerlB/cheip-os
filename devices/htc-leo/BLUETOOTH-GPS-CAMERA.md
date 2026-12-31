# HTC HD2: Bluetooth, GPS and camera (design notes)

State of December 2026. "Tested" means done on the phone and the result was
read; "believed" means deduced and not tried. The GPS and camera sections are
unchanged since the first reading of the sources.

Ranking by what can be done soon:

1. **Bluetooth**: the chip answers HCI on the real driver path (tested live,
   without reboot). Two kernel patches (0061, 0074) make the device tree
   variant work; not booted yet. The radio needs a firmware file that only
   the user can provide.
2. **Torch**: works, but see "Flash LED" below (it may be driving the wrong
   pin).
3. **GPS**: needs the modem link (shared-memory SMD and RPC) that does not
   exist in this kernel yet.
4. **Camera**: no mainline driver for the sensor or the camera pipeline.

## 1. Bluetooth

### Status (28 December 2026): works on the phone

- Bluetooth is in the **default device tree** (patch 0062; the old `-bt` file
  is only an include now). `hci0` comes up at every boot.
- The radio needs the patch RAM file `brcm/BCM4329B1.hcd`, which is not in
  this repository. Put it on the phone with
  `tools/htc-leo-bt-install.sh --iface <interface> --cycle` (public generic
  BCM4329 patch, checked on the PC before sending; or your own HTC file with
  `--file`). After it, the kernel says `BCM4329B1 ... Patch` and
  `Generic FMRX 37.4 MHz`, and a scan found a nearby phone. Not tried yet:
  pairing, data, audio, the chip's Bluetooth address (it has a made-up one
  after the patch), low power mode (`host-wakeup`), `max-speed`.
- Do not use `btattach` on this phone (it left three processes stuck); the
  serdev path of the device tree is the one that works.

### When the patch is loaded at boot (31 December 2026): written, not booted

Problem: the Bluetooth driver was built into the kernel. It probed at about
2.5 s, before the root file system exists, so the kernel did not find
`/lib/firmware/brcm/BCM4329B1.hcd` (`BCM: firmware Patch file not found`).
An OpenRC service (`htc-leo-bt-patch`) then powered the chip off for 15 s and
on again, and the patch loaded at about 43 to 46 s.

Fix: the driver is now a module (`CONFIG_BT_HCIUART=m`; `CONFIG_BT_BCM`
follows, `CONFIG_BT` stays built in). It is not loaded until udev sees the
`brcm,bcm4329-bt` device (the module has an alias for it, checked in
`hci_bcm.c`; `serdev_device_uevent` sends a `MODALIAS`), which is after the
disk is mounted. The chip stays unpowered until then (`bcm_open` powers it
when the driver registers `hci0`, see `hci_serdev.c`). When the driver
loads, `btbcm_initialize` finds the file and loads the patch in the same
first start: no second power cycle, no wait, no service. The package also
ships `/etc/modules-load.d/htc-leo-bt.conf` (`hci_uart`) so the module is
loaded even if udev does not do it. The old service is removed.

What this changes and what it does not:

- No kernel code changed, so no new patch (0001 to 0092 still apply in order
  on the pinned tree). Only the two config files and the package.
- The driver code is unchanged, so the commands sent to the chip are the
  same as before (the ones in `btbcm.c` and `hci_bcm.c`, for example
  `0xfc79`, `0xfc2e`, the patch RAM records `0xfc4c` and launch `0xfc4e`).
  Nothing new is sent; `0xfc14`, `0xfc16`, `0xfc17` appear nowhere in these
  two files, and `btattach` is not used.
- The patch still loads only if the file is on the phone before the module
  loads. The file is not in any package: install it once with
  `tools/htc-leo-bt-install.sh` (without `--cycle` a reboot is enough now; with
  `--cycle` the chip is power cycled at once, as before).
- Checked: the patch chain applies; `drivers/bluetooth` compiles for ARM with
  the new config (gcc 15, W=1, no warning); `BT_HCIUART=m`, `BT_BCM=m`,
  `BT_HCIUART_BCM=y` after `olddefconfig`. Not checked: the final
  `hci_uart.ko` link and module load on the phone, the time at which hci0
  is patched (expected a few seconds after udev starts, to be measured with
  `dmesg | grep -i -e Bluetooth -e hci_uart`), a full image build.
- Rejected: a kernel patch that retries the firmware (a power cycle with an
  unknown safe delay would still be needed, because `bcm_setup` already reset
  and talked to the chip); and keeping the service but starting it earlier
  (the 15 s power-off would stay). With a module neither is needed.

### What the hardware is

The BCM4329 combo chip: Wi-Fi on SDIO (`sdcc1`), Bluetooth on UART1DM. From
the HTC downstream sources (`board-htcleo.c`, `board-htcleo-rfkill.c`):

| Signal | Pin | Note |
|---|---|---|
| UART RTS, CTS, RX, TX | GPIO 43, 44, 45, 46 | TLMM function 2 = UART1DM, Android used pull-up, 8 mA |
| BT_RESET_N | GPIO 146 | low resets the chip |
| BT_SHUTDOWN_N (BT_REG_ON) | GPIO 128 | chip runs when 146 and 128 are both high |
| BT_CHIP_WAKE | GPIO 57 | host holds it high while the chip is in use (TLMM config call returns -5, harmless, the line still goes high) |
| BT_HOST_WAKE | GPIO 37 | chip wakes the host (not used) |

UART1DM is `serial@a0200000` (IRQ 44), clock regime id 78 (80 is UART2DM).

### Tested on the phone, without reboot (7.1.6 image 7)

Done with a test copy of `msm_serial` (`ttyBTM0`, same code, forced UARTDM
v1.3, one clock) plus a small module `hd2btprobe` (pin mux and clock regime
through the exported `msm_proc_comm`), then raw tools. Sources in
`tools/bt/live/`.

1. **Pins and clock enable** work (TLMM func 2 on 43..46, regime 78 enable).
2. **The UART clock is 19.2 MHz** after enable. `msm_serial` divides by 16 and
   n, so 115200 baud is impossible with it (it can only make 100000 or
   150000). The modem accepts `PCOM_CLK_REGIME_SEC_SEL_SPEED` (regime id, speed
   number 1..15); this is what the UEFI ClockDxe does. Measured (by timing
   the TX line) speed number to clock:
   1=3.84M, 2=7.349M (nominal 7.3728M, -0.3 %), 3=7.68M, 4=14.74M,
   5=15.36M, 6=15.97M, 7=24.0M, 8=32.0M, 9=39.9M, 10=48.0M, 11=51.2M,
   12=56.0M, 13=58.95M, 14=61.4M, 15=64.0M. The speed survives a regime
   disable and enable. With this table `msm_serial`'s own divider search gives
   exact 115200, 921600 and 3000000 (checked in a simulation of its code).
   Patch 0074 puts this in the clock driver.
3. **Hardware flow control is required.** Without CTS_CTL and RX_RDY_CTL the
   UART keeps RTS (GPIO 43) high and the chip never answers. `msm_serial` only
   enables them with `CRTSCTS`, which `hci_bcm` sets, so the normal path is
   fine; a plain `stty` test must use `crtscts`.
4. **The chip answers HCI**: Reset OK, version: HCI 4, LMP 4, manufacturer
   0x000f (Broadcom), LMP subversion 0x4217 (BCM4329B1, "002.002.023
   build 0000"), features `ff ff 8f fe 9b ff 79 83`. The address is not the
   all-zero one (not recorded here).
5. **Baud change** (vendor command 0xfc18) works: 115200 -> 921600 ->
   3000000 -> 115200, every step answered (reset and version). Without the
   firmware patch, though, `hci_bcm` does not change the baud (it only does it
   after loading the firmware).
6. **Power sequence**: both GPIO high at once, then 100 ms (what `hci_bcm`
   does) worked 3 out of 3.
7. **Real driver on the test tty**: `btattach -B /dev/ttyBTM0 -P bcm -S 115200`
   (first run on a fresh chip): `hci0` up, `BCM: chip id 41`,
   `BCM4329B1 (002.002.023) build 0000`, "firmware Patch file not found"
   (names tried: `brcm/BCM4329B1.htc,leo.hcd`, `BCM4329B1.hcd`,
   `BCM.htc,leo.hcd`, `BCM.hcd`). `bluetoothd` and `bluetoothctl power on` OK.
7b. **Scan finds nothing without the firmware**: 15 s scan, 0 devices; a raw
   Inquiry returns a Hardware Error event (`04 10 01 00`). The radio of an
   unpatched ROM is silent, as the 3.0 work already reported. So the real
   test of the radio needs the `.hcd`.
8. **A bug to avoid (kernel)**: `btattach -P bcm` (line discipline path) failed
   3 times out of 3 on a freshly powered chip: with the tty speed set, the
   line discipline sends `0xfc18` before the reset (`hu->oper_speed`), the
   chip did not answer (`command 0xfc18 tx timeout`, `Reset failed (-110)`).
   Killing `btattach` after that left processes stuck in `D` state in
   `hci_unregister_dev -> __synchronize_srcu` and the tty unusable until
   reboot. Not understood. The serdev path (the `-bt` device tree, which is
   the production path) does not send the early command when no `max-speed`
   is set. Do not repeat the `btattach` test on that phone state. A
   pending patch (0075) disables the early baud command for this chip if the
   serdev path ever shows the same thing.

NOT tested: the serdev path on the real `-bt` device tree (needs a boot),
patches 0061 and 0074 booted, firmware download (no `.hcd` available), the
radio with the patch, setting the device address, host wake, `max-speed`,
audio.

### Kernel patches

- `kernel/0060-dts-htc-leo-bluetooth-test-variants.patch` (already in image
  7): two extra device trees. `qcom-qsd8250-htc-leo-bt.dtb` with the UART1DM
  node (`qcom,msm-uartdm-v1.3`, one clock id 78) and the `bluetooth` child
  (`brcm,bcm4329-bt`: shutdown 128, reset 146 active low, device-wakeup
  57), and `-btuart.dtb` with the port alone. The default device tree is not
  touched.
- `kernel/0061-dts-htc-leo-bluetooth-pins-pull-up.patch`: pins 43..46 with
  pull-up and 8 mA like Android (RTS and TX had no bias in 0060).
- `kernel/0074-clk-qsd8250-set-the-uart1dm-rate-with-sel-speed.patch`: for
  clock 78 only, `set_rate` rounds up to the table above and calls
  `SEC_SEL_SPEED`. Other clocks unchanged. Compiles; not booted.
- `kernel/pending/0075-bluetooth-hci_bcm-bcm4329-no-early-baudrate.patch`:
  not tried, only if the first boot shows the early baud problem. Not in the
  APKBUILD.

The APKBUILD takes 0061 and 0074 (pkgrel 9). Checked: all patches apply in
order on the pristine tree, device trees build, default device tree
unchanged (same SHA-256 as the phone's).

### Remaining unknowns, in order of risk

1. **Firmware.** `BCM4329B1.hcd` (about 17.7 kB in the Android ICS image) is
   not in `linux-firmware`. Only the user can take it from their own Android
   (`find /system -iname '*.hcd'`). It never goes in git. Without it the
   radio is silent (tested).
2. **Patching twice** hung the chip in the 3.0 work; the cure was removing
   power for about 15 s. `bt-test.sh cycle` unbinds the driver, waits, binds.
3. **When the firmware is read.** The Bluetooth code used to be built in and
   probed at about 2 s, before the root file system. It is a module now (see
   "When the patch is loaded at boot"); to be confirmed on a boot.
4. **Device address.** Real one was in NAND. A patched 4329B1 may show a
   random one. Set later with `local-bd-address` in the device tree or
   `btmgmt`.
5. **Speed up** after the firmware works: `max-speed = <921600>` (3 Mbaud
   worked at HCI level in the live tests; keep 921600 first). Test that
   with a boot where the early command is known to work (see item 8 above and
   pending 0075).
6. **Low power mode** (`BT_HOST_WAKE`) is left out.
7. **bluetoothd** is not in the default runlevel; the shell's switch needs it.
8. **Wi-Fi and BT share the chip power** only through different GPIOs (Wi-Fi
   GPIO 129); not tried together.

### How to test (one boot, then the firmware)

Tools in `tools/bt/`:

- `bt-boot-entry.sh <ESP> on [bt|btuart]` (run as root on the PC with the card
  mounted, or on the phone with the right path): makes a one-shot boot entry
  `loader/entries/pmos-bt+1.conf` using the `-bt` device tree (boot counting of
  systemd-boot: one try, then the normal entry). `off` removes it, `show`
  prints. The normal `pmos.conf` is not changed.
- `bt-test.sh status|fw|cycle|scan` on the phone.
- `bt-live.sh` and `build-live.sh`: the no-reboot loop used for the tests
  above (needs the module build in a container; for developers).

Steps:

1. Build the image with 0061 and 0074 (kernel pkgrel 9). Write the card.
2. `sudo sh bt-boot-entry.sh <ESP mount> on`, boot once. On the phone:
   `sh bt-test.sh status`. Success: `hci0: BCM: chip id 41`, `BCM4329B1`,
   "Patch file not found", `/sys/class/bluetooth/hci0`. Failure with
   `Reset failed (-110)`: send `dmesg | grep -i -e bluetooth -e uart` and try
   the `-btuart` entry.
3. Put the user's own `BCM4329B1.hcd` in `/lib/firmware/brcm/`, then
   `sh bt-test.sh cycle`. Success: no timeout, `hci0` stays up.
4. `sh bt-test.sh scan`: a phone with Bluetooth visible must appear.
5. Later, one at a time: `max-speed`, address, host wake, audio.

## 2. GPS

Verified in the sources:

- Neither `board-htcleo.c` nor any HD2 driver has a GPS pin or driver. The
  GPS (gpsOne) is inside the modem processor.
- The downstream SMD driver (`smd_tty.c`) has a channel `GPSNMEA` (number 27):
  the modem can emit NMEA text over shared memory. The position session itself
  is started over the modem's ONC RPC (the program is believed to be the
  "pdsm"/"pdapi" one; not read).
- The 3.0 notes of akprof2000 show the modem is alive and that AT commands
  work on the `DS` channel; they say nothing about GPS.

Why it is not close: this kernel has no SMD at all (`msm_proc_comm` only does
clocks, pins, regulators). GPS needs the same layer as calls and audio:
SMD (shared memory FIFOs), the RPC router over it, then a client. The
telephony agent's work on SMD is the prerequisite.

The shell's contract is already there: `shell/src/modem.rs` reads
`/run/cheip-gnss/nmea` (a GGA or RMC line, fresher than 30 s) and otherwise
asks ModemManager. For the HD2 a small device-side daemon would have to
write that file; the shell does not change.

Smallest milestone, after SMD exists: open `GPSNMEA` read-only and see whether
any NMEA text flows with the sky in view (it may need the RPC session first).
Then a minimal RPC client to start and stop a session. No A-GPS data is
available, so a cold start outdoors can take several minutes.

## 3. Camera

A fuller study (clocks, supplies, VFE, options, first tests) is in
[`CAMERA.md`](CAMERA.md); this section is the short first reading.

Verified in the sources:

- Sensor Samsung S5K3E2FX, 5 MP, I2C address 0x10 (`0x20 >> 1`) on the same
  bus as the touch screen, reset on GPIO 144, camera interface pins GPIO 0 to
  15 (function 1: 12 data, PCLK, HSYNC, VSYNC and MCLK on 15), the camera
  pipeline (VFE) with interrupt `INT_VFE`. The phone has the rear camera only
  (believed).
- It works with the downstream `msm_camera` v1, `msm_vfe8x` and `s5k3e2fx`
  drivers: akprof2000 got raw 8-bit Bayer frames, 1296x972 at about 30 fps
  and stills, with their own user space (no Qualcomm library) on the 3.0
  kernel. So the hardware is fine.

Why not now:

- Mainline has no driver for this pipeline and none for this sensor.
  A port means a V4L2 sensor driver (register tables are in the downstream
  GPL source), a driver for the VFE/CAMIF/AXI write master, the clocks and
  rails through proc_comm, and a software ISP in user space (Bayer to RGB).
- The shell does the camera with libcamera through GStreamer and reads the
  sensors from the device tree (`/sys/class/video4linux/*/device/of_node`), so
  a plain V4L2 node is not enough: libcamera needs a pipeline handler too.
  Estimate: several weeks. Do not start before charging, display and modem.

### Flash LED and the shell's torch button

Verified: `/sys/class/leds/flash` exists, `brightness` is group `video`
writable (udev rule `90-cheip.rules`), the user `cheip` is in `video`, and the
shell's torch writes to any LED whose name contains "flash" or "torch". So the
button will work.

But: the LED node drives GPIO 143. In the HTC code that is the FLASH pin of the
AAT1271 driver chip (full current, and the downstream driver switches it off
after 600 ms on purpose); the TORCH (movie mode) pin is GPIO 159 and is set
with a train of 2 microsecond pulses (19 pulses, then 4: "half" level). Held
on by the shell, GPIO 143 is believed to run the LED at flash current without
a limit: heat and battery sag, to be tried for seconds only. A proper torch
needs a small LED driver for the pulse sequence on GPIO 159 (the GPIO chip is
"can sleep", so the 2 microsecond timing needs care). Not written.

## Sources

- HTC downstream: `tytung/android_kernel_htcleo-2.6.32`,
  `marc1706/hd2_kernel` (`board-htcleo.c`, `board-htcleo-rfkill.c`,
  `bcm_bt_lpm.h`, `smd_tty.c`, `board-mahimahi-flashlight.c` for the AAT1271
  sequence).
- `HTC-Leo-Revival-Project/HtcHd2Pkg`, `ClockDxe.c` (clock numbers).
- `akprof2000/htc-hd2-postmarketos`, `out/btsetup`, `logs`, status notes
  (Bluetooth and camera on the 3.0 kernel).
