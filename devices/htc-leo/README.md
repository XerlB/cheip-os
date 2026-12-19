# HTC HD2 (`htc-leo`)

Snapdragon S1 QSD8250 (one Scorpion core, ARMv7, 1 GHz), about 452 MB of RAM
seen by Linux (448 MB T8585; 576 MB on the T-Mobile US model), Adreno 200,
4.3" 480x800, microSD.

**Work in progress: the plain postmarketOS image builds and starts on a real
phone (kernel, initramfs, USB network, keys, touch, Wi-Fi scan). Cheip OS
itself has not been started on it yet.**

## Where it stands

Tested on a phone in December 2026 (initramfs debug shell, telnet over USB).

| Part | State | Note |
|---|---|---|
| Boot, clocks, pinctrl, interrupts | works | needs the `winceclocks` branch of the kernel (see below) |
| microSD (`sdcc2`) | works | PIO, a few `-110` retries at card init; the system lives here |
| USB device (NCM) | works | host sees `18d1:d001`, phone is `172.16.42.1`; needs USB clock 53 and no VBUS detection (patches 0001, 0002) |
| Keys | works | power/hangup (same key), volume, call, windows, home, back |
| Key backlight, flash LED | works | |
| Framebuffer | works | the one the UEFI leaves on screen (simpledrm), colours checked |
| Vibrator | works | `gpio-vibrator`; the pin needs its pinctrl state (modem TLMM configuration), without it nothing vibrates |
| Display driver (MDP) | **no driver** | |
| GPU (Adreno 200) | **no node** | `drm/msm` has an A200 entry, nothing wires it to this SoC |
| Touch | works | `htcleo-ts` driver (patch 0003), I2C 0x15, one and two fingers, scaled to 480x800 |
| Wi-Fi (BCM4329) | works | scan checked, no connection tried; needs firmware and nvram files that are **not** in this repository (see below) |
| Bluetooth (BCM4329) | **no node** | |
| Battery gauge | works | DS2746 on I2C 0x26 (patch 0004): voltage is right, current scale and capacity curve are estimates |
| Charging | **no** | |
| Audio, modem, camera, sensors, sleep | **no** | |

Two limits to know before investing time:

- **Memory.** Cheip OS asks for 1 GB of RAM. This phone has about half.
  The kernel here enables zram; the Android apps (Waydroid) are not
  realistic, and the port may never be accepted as `ready`.
- **Wi-Fi files.** `brcmfmac` needs `brcm/brcmfmac4329-sdio.bin`
  (`linux-firmware-brcm`) and an nvram file `brcm/brcmfmac4329-sdio.txt`.
  The nvram is board specific and is not shipped by linux-firmware; a
  generic BCM4329 one (from ChromiumOS) was enough to start the chip and scan,
  with a made-up MAC address. Put your own in `/lib/firmware/brcm/`.

## Boot chain

```
HSPL (HTC)  ->  EDK2 UEFI  ->  systemd-boot  ->  Linux
                       \______ microSD card ______/
```

On the phone used here the UEFI (`LEOIMG.nbh`, flashed through HSPL) replaced
MAGLDR and the Android in NAND, and starts from HSPL directly. It starts
`\EFI\BOOT\BOOTARM.EFI` from the card by default. cLK can sit in between
instead.

- [HtcLeoPkg](https://github.com/HTC-Leo-Revival-Project/HtcLeoPkg)
  (release `2611.01`) is the UEFI whose boot menu was read for this port.
  [HtcHd2Pkg](https://github.com/HTC-Leo-Revival-Project/HtcHd2Pkg) is its
  newer rewrite (release `alpha`: `uefi.img`, `LEOIMG.nbh`).
- The UEFI carries only a minimal device tree (interrupts, timer, memory,
  framebuffer). The full one comes from the `devicetree` line of the
  systemd-boot entry. Verified on this hardware, with the flat
  `qcom-qsd8250-htc-leo.dtb` at the root of the card's first partition.

## What's here

- `device.json`: status.
- `device-htc-leo/`: the postmarketOS device package (the downstream one in
  pmaports `device/archived` cannot run Cheip OS, which needs DRM/KMS).
- `kernel/`: `linux-htc-leo`,
  [HTC-Leo-Revival-Project/linux](https://github.com/HTC-Leo-Revival-Project/linux)
  branch `winceclocks`, commit `1bf2945` (7.1.6). The modem of the phone used
  here answers `UNREGISTERED` to `PCOM_CLKCTL_RPC_ENABLE`, so every clock
  failed on the older `17e4827`. Patches on top: the USB controller as a
  plain peripheral and the device tree (USB clock 53, key matrix), the touch
  driver, the battery gauge driver, and the device tree for touch, battery
  and Wi-Fi. The modem refuses `SET_RATE` for every clock: the UEFI sets the
  microSD clock rate, and the Wi-Fi controller (`sdcc1`) runs on the rate the
  modem leaves it. The clock numbers are the modem's own: SDC1 is 66 (card)
  and 17 (bus), SDC2 is 67 and 16.
  `config-htc-leo.armv7` is the tree's `qsd8250_defconfig` merged with
  `config-additions`:

  ```sh
  make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- qsd8250_defconfig
  ./scripts/kconfig/merge_config.sh -m .config config-additions
  make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig
  ```

- `APKBUILD` + `files/`: `cheip-device-htc-leo` (interface scale for a 480
  pixel wide screen).
- `.github/workflows/htc-leo-image.yml` (fork only, not part of a pull
  request): builds plain postmarketOS, artifact `htc-leo-image`: a GPT
  card image with `EFI/BOOT/BOOTARM.EFI` (systemd-boot), the kernel and the
  device tree on the first partition. For the first boots, remove `quiet`
  from `loader/entries/pmos.conf` on the card to see the messages.

The interface is drawn by the CPU: with no `/dev/dri/renderD128` the Cheip
session picks `linuxkms-software` by itself.

## The phone used for the port

Read from the bootloader screen (hold Volume Down while powering on):

```
PB81100  HX-BC
SPL-2.08.HSPL 8G  XE
CotullaHSPL  0x50
```

`T8585` (448 MB), per issue #18. HSPL is already there, so custom images
can be flashed. In this mode the PC sees it as USB `0bb4:00ce`. The screen
does not say whether cLK or MAGLDR is installed.

## Flashing

Done once on the phone used here, with HSPL already installed: flash
`LEOIMG.nbh` (HtcHd2Pkg `alpha`) through HSPL. This **replaces MAGLDR and the
Android in NAND**. Do **not** flash radio or SPL for this port, and ask
before any write to NAND. A bad SPL flash is the one mistake that cannot be
undone over USB. Plug the cable in before powering on, the debug shell needs
it.

## Order of work

1. ~~Plain postmarketOS starts from the card and shows its console.~~ done
2. ~~USB network.~~ done (telnet `172.16.42.1:23` from the debug shell)
3. ~~Fixes to the nodes that are already there.~~ done (clocks, USB, keys)
4. ~~Touch~~ done (port of `board-htcleo-ts.c` from the 2.6.32 kernels).
5. ~~Battery gauge, Wi-Fi scan.~~ done
6. Cheip OS on the software renderer; measure memory use.
7. Charging, microSD init that sometimes fails at boot (`-110`).
8. Display driver, then GPU.

## References

- [akprof2000/htc-hd2-postmarketos](https://github.com/akprof2000/htc-hd2-postmarketos):
  postmarketOS on the downstream 3.0 kernel, from the card. It cannot run
  Cheip OS, but its drivers and notes help for touch and Wi-Fi.
- [HTC-Leo-Revival-Project/cLK](https://github.com/HTC-Leo-Revival-Project/cLK)
- [Issue #18](https://github.com/cheipstudio-cmyk/cheip-os/issues/18)

No HTC files are in this repository.
